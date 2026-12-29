//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2026.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

/* Compares the concurrent queues of density under different levels of contention. It is a separate program, because
    bench_framework measures the duration of single-threaded functions.

    queue_contention_bench <queue> <workload> [options]

    Every execution measures one queue with one workload, and prints one line. To compare the queues, execute them
    alternately many times on an idle machine, and use the median.

    queue:      see dispatch_queue. "none" is the workload without any queue, to be subtracted from the others.
    workload:   pairs   every thread does a put and then a consume, so the queue is almost empty
                batch   every thread does 1000 puts and then 1000 consumes
                split   some threads put, the others consume. The size of the queue is limited to 4096
    options:    -threads:N  number of threads
                -producers:N  number of threads that put, only for split. By default they are half of the threads
                -work:N     iterations of a dummy loop done by every thread after every put and every consume
                -hold:N     iterations of the dummy loop done while consuming, before the commit
                -size:N     size of the elements, 8 or 256
                -ms:N       duration of the measure
                -pin        binds every thread to a logical core (Linux only)
                -latency    prints the percentiles of the duration of puts and consumes. The throughput is lower, because
                            of the calls to the clock */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <density/conc_heter_queue.h>
#include <density/heter_queue.h>
#include <density/lf_heter_queue.h>
#include <density/sp_heter_queue.h>
#include <string>
#include <thread>
#include <vector>
#if defined(__linux__)
#include <pthread.h>
#endif

namespace density_bench
{
    using Clock = std::chrono::steady_clock;

    struct Options
    {
        std::string m_queue, m_workload;
        unsigned    m_threads = 1, m_work = 0, m_hold = 0, m_size = 8, m_ms = 200,
                    m_producers = 0;
        bool        m_pin = false, m_latency = false;
    };

    template <size_t SIZE> struct Element
    {
        uint64_t m_value;
        uint64_t m_other[SIZE / sizeof(uint64_t) - 1];
        explicit Element(uint64_t i_value) : m_value(i_value)
        {
            for (auto & other : m_other)
                other = i_value;
        }
    };
    template <> struct Element<8>
    {
        uint64_t m_value;
        explicit Element(uint64_t i_value) : m_value(i_value) {}
    };

    /** Dummy computation, that does not access the memory */
    class Work
    {
        uint64_t m_state;

      public:
        explicit Work(uint64_t i_seed) : m_state(i_seed * 0x9E3779B97F4A7C15ull + 1) {}
        void run(unsigned i_mean_iterations)
        {
            if (i_mean_iterations == 0)
                return;
            // from 50% to 150% of the mean, so that the threads don't go in step
            auto const count = i_mean_iterations / 2 + (m_state >> 33) % (i_mean_iterations + 1);
            for (uint64_t i = 0; i < count; i++)
                m_state = m_state * 0xD1342543DE82EF95ull + 0x2545F4914F6CDD1Dull;
        }
        uint64_t state() const { return m_state; }
    };

    /** Histogram with a resolution of 1/16 */
    class Histogram
    {
        std::vector<uint64_t> m_counts = std::vector<uint64_t>(64 * 16);

      public:
        void add(uint64_t i_value)
        {
            unsigned exponent = 0;
            while ((i_value >> exponent) >= 32)
                exponent++;
            m_counts[exponent * 16 + static_cast<size_t>(i_value >> exponent)]++;
        }
        void add(const Histogram & i_other)
        {
            for (size_t i = 0; i < m_counts.size(); i++)
                m_counts[i] += i_other.m_counts[i];
        }
        uint64_t percentile(double i_fraction) const
        {
            uint64_t total = 0, partial = 0;
            for (auto count : m_counts)
                total += count;
            for (size_t i = 0; i < m_counts.size(); i++)
            {
                partial += m_counts[i];
                if (partial > 0 && static_cast<double>(partial) >= static_cast<double>(total) * i_fraction)
                    return i < 32 ? i : static_cast<uint64_t>(16 + i % 16) << (i / 16 - 1);
            }
            return 0;
        }
    };

    /* Ways to use a queue */

    template <typename QUEUE, typename ELEMENT> struct ReuseConsume
    {
        using Queue   = QUEUE;
        using Consume = typename QUEUE::consume_operation;
        static void put(QUEUE & i_queue, uint64_t i_value) { i_queue.push(ELEMENT(i_value)); }
        template <typename FUNC> static bool consume(QUEUE & i_queue, Consume & i_consume, FUNC && i_func)
        {
            if (!i_queue.try_start_consume(i_consume))
                return false;
            i_func(i_consume.template element<ELEMENT>().m_value);
            i_consume.commit();
            return true;
        }
    };

    /** The consumers don't use the processor when the queue is empty. The timeout is necessary only to terminate the test. */
    template <typename QUEUE, typename ELEMENT> struct Wait : ReuseConsume<QUEUE, ELEMENT>
    {
        using Consume = typename QUEUE::consume_operation;
        static bool start(QUEUE & i_queue, Consume & i_consume, std::true_type)
        {
            // with the lock-free queues it is faster to reuse a consume_operation, but the functions that wait return a new one
            if (i_queue.try_start_consume(i_consume))
                return true;
            i_consume = i_queue.try_start_consume_for(std::chrono::milliseconds(20));
            return !i_consume.empty();
        }
        static bool start(QUEUE & i_queue, Consume & i_consume, std::false_type)
        {
            i_consume = i_queue.try_start_consume_for(std::chrono::milliseconds(20));
            return !i_consume.empty();
        }
        template <typename FUNC> static bool consume(QUEUE & i_queue, Consume & i_consume, FUNC && i_func)
        {
            using IsBlocking = std::is_same<QUEUE, density::conc_heter_queue<>>;
            if (!start(i_queue, i_consume, std::integral_constant<bool, !IsBlocking::value>()))
                return false;
            i_func(i_consume.template element<ELEMENT>().m_value);
            i_consume.commit();
            return true;
        }
    };

    template <typename QUEUE, typename ELEMENT> struct NewConsume
    {
        using Queue = QUEUE;
        struct Consume
        {
        };
        static void put(QUEUE & i_queue, uint64_t i_value) { i_queue.push(ELEMENT(i_value)); }
        template <typename FUNC> static bool consume(QUEUE & i_queue, Consume &, FUNC && i_func)
        {
            auto consume = i_queue.try_start_consume();
            if (!consume)
                return false;
            i_func(consume.template element<ELEMENT>().m_value);
            consume.commit();
            return true;
        }
    };

    template <typename QUEUE, typename ELEMENT> struct Reentrant
    {
        using Queue   = QUEUE;
        using Consume = typename QUEUE::reentrant_consume_operation;
        static void put(QUEUE & i_queue, uint64_t i_value) { i_queue.reentrant_push(ELEMENT(i_value)); }
        template <typename FUNC> static bool consume(QUEUE & i_queue, Consume & i_consume, FUNC && i_func)
        {
            if (!i_queue.try_start_reentrant_consume(i_consume))
                return false;
            i_func(i_consume.template element<ELEMENT>().m_value);
            i_consume.commit();
            return true;
        }
    };

    /** The workload without any queue: every thread gets the values it has put */
    struct NoQueue
    {
        struct Queue
        {
        };
        struct Consume
        {
        };
        static std::vector<uint64_t> & values()
        {
            static thread_local std::vector<uint64_t> s_values;
            return s_values;
        }
        static void put(Queue &, uint64_t i_value) { values().push_back(i_value); }
        template <typename FUNC> static bool consume(Queue &, Consume &, FUNC && i_func)
        {
            if (values().empty())
                return false;
            i_func(values().back());
            values().pop_back();
            return true;
        }
    };

    struct alignas(256) ThreadState
    {
        std::atomic<uint64_t> m_put{0}, m_consumed{0};
        uint64_t              m_put_sum = 0, m_consumed_sum = 0, m_failed = 0, m_sink = 0;
        Histogram             m_put_latency, m_consume_latency;
    };

    inline void pin_thread(unsigned i_index)
    {
#if defined(__linux__)
        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(i_index % std::thread::hardware_concurrency(), &set);
        pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
#else
        (void)i_index;
#endif
    }

    template <typename POLICY> int run(const Options & i_options)
    {
        typename POLICY::Queue   queue;
        std::vector<ThreadState> states(i_options.m_threads);
        std::atomic<bool>        go{false}, stop{false}, measuring{false};
        std::vector<std::thread> threads;

        bool const     split          = i_options.m_workload == "split";
        unsigned const producer_count = !split ? i_options.m_threads
                                               : i_options.m_producers != 0 ? i_options.m_producers
                                                                            : i_options.m_threads / 2;
        uint64_t const batch_size     = i_options.m_workload == "batch" ? 1000 : 1;

        for (unsigned index = 0; index < i_options.m_threads; index++)
        {
            threads.emplace_back([&, index] {
                if (i_options.m_pin)
                    pin_thread(index);
                auto &                   state = states[index];
                Work                     work(index + 1);
                typename POLICY::Consume consume_operation;
                uint64_t                 put_count = 0, consumed_count = 0;

                auto const timed = [&](Histogram & i_histogram, Clock::time_point i_begin) {
                    if (measuring.load(std::memory_order_relaxed))
                        i_histogram.add(static_cast<uint64_t>(
                          std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - i_begin)
                            .count()));
                };

                auto const put = [&] {
                    uint64_t const value = put_count * i_options.m_threads + index;
                    if (i_options.m_latency)
                    {
                        auto const begin = Clock::now();
                        POLICY::put(queue, value);
                        timed(state.m_put_latency, begin);
                    }
                    else
                    {
                        POLICY::put(queue, value);
                    }
                    state.m_put_sum += value;
                    state.m_put.store(++put_count, std::memory_order_relaxed);
                    work.run(i_options.m_work);
                };

                auto const consume = [&] {
                    auto const process = [&](uint64_t i_value) {
                        state.m_consumed_sum += i_value;
                        work.run(i_options.m_hold);
                    };
                    bool       consumed;
                    auto const begin = i_options.m_latency ? Clock::now() : Clock::time_point();
                    consumed         = POLICY::consume(queue, consume_operation, process);
                    if (consumed)
                    {
                        if (i_options.m_latency)
                            timed(state.m_consume_latency, begin);
                        state.m_consumed.store(++consumed_count, std::memory_order_relaxed);
                        work.run(i_options.m_work);
                    }
                    else
                    {
                        state.m_failed++;
                    }
                    return consumed;
                };

                while (!go.load())
                    std::this_thread::yield();

                while (!stop.load(std::memory_order_relaxed))
                {
                    if (!split)
                    {
                        for (uint64_t i = 0; i < batch_size; i++)
                            put();
                        for (uint64_t i = 0; i < batch_size; i++)
                            consume();
                    }
                    else if (index < producer_count)
                    {
                        // limit the size of the queue, with a check that doesn't depend on the queue
                        uint64_t consumed = 0;
                        for (auto & other : states)
                            consumed += other.m_consumed.load(std::memory_order_relaxed);
                        if (put_count * producer_count > consumed + 4096)
                        {
                            std::this_thread::yield();
                            continue;
                        }
                        for (int i = 0; i < 32; i++)
                            put();
                    }
                    else
                    {
                        for (int i = 0; i < 32; i++)
                            consume();
                    }
                }
                state.m_sink = work.state();
            });
        }

        auto const consumed_so_far = [&] {
            std::vector<uint64_t> result;
            for (auto & state : states)
                result.push_back(state.m_consumed.load(std::memory_order_relaxed));
            return result;
        };

        go.store(true);
        std::this_thread::sleep_for(std::chrono::milliseconds(60)); // warm up
        measuring.store(true);
        auto const begin_time  = Clock::now();
        auto const begin_cpu   = std::clock();
        auto const begin_count = consumed_so_far();
        std::this_thread::sleep_for(std::chrono::milliseconds(i_options.m_ms));
        auto const end_count = consumed_so_far();
        auto const seconds   = std::chrono::duration<double>(Clock::now() - begin_time).count();
        auto const cpu       = static_cast<double>(std::clock() - begin_cpu) / CLOCKS_PER_SEC / seconds;
        measuring.store(false);
        stop.store(true);
        for (auto & thread : threads)
            thread.join();

        // every element must have been consumed exactly once
        uint64_t put = 0, put_sum = 0, consumed = 0, consumed_sum = 0, failed = 0;
        for (auto & state : states)
        {
            put += state.m_put;
            put_sum += state.m_put_sum;
            consumed += state.m_consumed;
            consumed_sum += state.m_consumed_sum;
            failed += state.m_failed;
        }
        {
            typename POLICY::Consume consume_operation;
            while (POLICY::consume(queue, consume_operation, [&](uint64_t i_value) { consumed_sum += i_value; }))
                consumed++;
        }
        bool const correct =
          i_options.m_queue == "none" || (put == consumed && put_sum == consumed_sum);

        uint64_t total = 0, slowest = UINT64_MAX, fastest = 0;
        for (unsigned i = split ? producer_count : 0; i < i_options.m_threads; i++)
        {
            auto const count = end_count[i] - begin_count[i];
            total += count;
            slowest = (std::min)(slowest, count);
            fastest = (std::max)(fastest, count);
        }

        printf(
          "%s %s threads=%u producers=%u work=%u hold=%u size=%u mops=%.4f fairness=%.3f failed=%.4f cpu=%.1f",
          i_options.m_queue.c_str(),
          i_options.m_workload.c_str(),
          i_options.m_threads,
          producer_count,
          i_options.m_work,
          i_options.m_hold,
          i_options.m_size,
          static_cast<double>(total) / seconds / 1e6,
          fastest ? static_cast<double>(slowest) / static_cast<double>(fastest) : 0.,
          static_cast<double>(failed) / static_cast<double>((std::max)(consumed, uint64_t(1))),
          cpu); // average number of processors used. With msvc this is meaningless
        if (i_options.m_latency)
        {
            Histogram puts, consumes;
            for (auto & state : states)
            {
                puts.add(state.m_put_latency);
                consumes.add(state.m_consume_latency);
            }
            for (double const fraction : {0.5, 0.99, 0.999, 0.9999})
                printf(
                  " put_p%g=%llu consume_p%g=%llu",
                  fraction * 100,
                  static_cast<unsigned long long>(puts.percentile(fraction)),
                  fraction * 100,
                  static_cast<unsigned long long>(consumes.percentile(fraction)));
        }
        printf(" %s\n", correct ? "ok" : "ELEMENTS_LOST");
        return correct ? 0 : 1;
    }

    struct PauseBusyWait
    {
        void operator()() noexcept
        {
#if defined(__x86_64__) || defined(__i386__)
            __builtin_ia32_pause();
#endif
        }
    };

    template <size_t SIZE> int dispatch_queue(const Options & i_options)
    {
        using namespace density;
        using E                = Element<SIZE>;
        using T                = runtime_type<>;
        using A                = default_allocator;
        constexpr auto mult    = concurrency_multiple;
        constexpr auto single  = concurrency_single;
        constexpr auto seq_cst = consistency_sequential;
        constexpr auto relaxed = consistency_relaxed;

        using Lf        = lf_heter_queue<T, A, mult, mult, seq_cst>;
        using LfRelaxed = lf_heter_queue<T, A, mult, mult, relaxed>;
        using LfWaiting = lf_heter_queue<T, A, mult, mult, seq_cst, waiting_enabled>;
        using Sp        = sp_heter_queue<T, A, mult, mult>;
        using Conc      = conc_heter_queue<T, A>;

        auto const & queue = i_options.m_queue;
        if (queue == "none")
            return run<NoQueue>(i_options);
        if (queue == "conc")
            return run<ReuseConsume<Conc, E>>(i_options);
        if (queue == "conc_reentrant")
            return run<Reentrant<Conc, E>>(i_options);
        if (queue == "sp")
            return run<ReuseConsume<Sp, E>>(i_options);
        if (queue == "sp_pause")
            return run<ReuseConsume<sp_heter_queue<T, A, mult, mult, PauseBusyWait>, E>>(i_options);
        if (queue == "lf")
            return run<ReuseConsume<Lf, E>>(i_options);
        if (queue == "lf_new_consume")
            return run<NewConsume<Lf, E>>(i_options);
        if (queue == "lf_reentrant")
            return run<Reentrant<Lf, E>>(i_options);
        if (queue == "lf_relaxed")
            return run<ReuseConsume<LfRelaxed, E>>(i_options);
        if (queue == "lf_waiting") // no thread waits, to measure the cost of the option
            return run<ReuseConsume<LfWaiting, E>>(i_options);
        if (queue == "lf_wait")
            return run<Wait<LfWaiting, E>>(i_options);
        if (queue == "conc_wait")
            return run<Wait<Conc, E>>(i_options);

        // queues that don't support all the workloads
        bool const one_thread = i_options.m_threads == 1;
        bool const one_to_one = i_options.m_workload == "split" && i_options.m_threads == 2;
        if (queue == "lf_single" && (one_thread || one_to_one))
            return run<ReuseConsume<lf_heter_queue<T, A, single, single, seq_cst>, E>>(i_options);
        if (queue == "lf_single_waiting" && (one_thread || one_to_one))
            return run<ReuseConsume<
              lf_heter_queue<T, A, single, single, seq_cst, waiting_enabled>,
              E>>(i_options);
        if (queue == "lf_single_relaxed" && (one_thread || one_to_one))
            return run<ReuseConsume<lf_heter_queue<T, A, single, single, relaxed>, E>>(i_options);
        if (queue == "unprotected" && one_thread)
            return run<ReuseConsume<heter_queue<T, A>, E>>(i_options);

        fprintf(stderr, "unknown queue, or not usable with this workload: %s\n", queue.c_str());
        return 2;
    }

} // namespace density_bench

int main(int argc, char * argv[])
{
    using namespace density_bench;

#if !defined(NDEBUG)
    fprintf(stderr, "WARNING: this is a debug build!\n");
#endif

    Options options;
    if (argc < 3)
    {
        fprintf(stderr, "see the comment at the beginning of queue_contention_bench.cpp\n");
        return 2;
    }
    options.m_queue    = argv[1];
    options.m_workload = argv[2];
    for (int i = 3; i < argc; i++)
    {
        if (sscanf(argv[i], "-threads:%u", &options.m_threads) == 1)
            continue;
        if (sscanf(argv[i], "-producers:%u", &options.m_producers) == 1)
            continue;
        if (sscanf(argv[i], "-work:%u", &options.m_work) == 1)
            continue;
        if (sscanf(argv[i], "-hold:%u", &options.m_hold) == 1)
            continue;
        if (sscanf(argv[i], "-size:%u", &options.m_size) == 1)
            continue;
        if (sscanf(argv[i], "-ms:%u", &options.m_ms) == 1)
            continue;
        if (strcmp(argv[i], "-pin") == 0)
            options.m_pin = true;
        else if (strcmp(argv[i], "-latency") == 0)
            options.m_latency = true;
        else
        {
            fprintf(stderr, "unrecognized commandline argument: %s\n", argv[i]);
            return 2;
        }
    }
    auto const & workload = options.m_workload;
    if (
      (workload != "pairs" && workload != "batch" && workload != "split") || options.m_threads == 0 ||
      (workload == "split" && options.m_producers == 0 && options.m_threads % 2 != 0) ||
      (options.m_producers != 0 && (workload != "split" || options.m_producers >= options.m_threads)) ||
      (options.m_size != 8 && options.m_size != 256))
    {
        fprintf(stderr, "invalid workload, number of threads or size\n");
        return 2;
    }
    return options.m_size == 8 ? dispatch_queue<8>(options) : dispatch_queue<256>(options);
}
