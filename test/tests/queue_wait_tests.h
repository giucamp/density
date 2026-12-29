//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2026.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

#pragma once
#include "../test_framework/density_test_common.h"

//

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <density/density_common.h>
#include <density/runtime_type.h>
#include <functional>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>
#if defined(__linux__)
#include <time.h>
#endif

/* Tests for the functions of the queues that wait for an element. They are templates, because the blocking and the
    lock-free queues have the same functions. */
namespace density_tests
{
    namespace wait_tests
    {
        // f_default_construct is required by start_dyn_push
        using RuntimeType =
          density::runtime_type<density::default_type_features, density::f_default_construct>;
        using Clock = std::chrono::steady_clock;
        using std::chrono::milliseconds;

        /** Number of threads to use all the processors */
        inline size_t thread_count()
        {
            return (std::min)((std::max)(std::thread::hardware_concurrency(), 4u), 64u);
        }

        /** Timeout of the waits that must be ended by an element. See WokenChecker. */
        constexpr std::chrono::seconds s_watchdog{10};

        /** Time given to the other threads to begin to wait. If it is not enough the tests succeed anyway. */
        constexpr milliseconds s_settle_time{5};

        /** Checks that a wait has been ended by a notification. If the notification is lost the consume is not empty anyway,
            because the queue is checked again when the timeout expires. */
        class WokenChecker
        {
            Clock::time_point const m_start = Clock::now();

          public:
            ~WokenChecker() { DENSITY_TEST_ASSERT(Clock::now() - m_start < s_watchdog); }
        };

        template <typename QUEUE> struct NonReentrant
        {
            using Queue   = QUEUE;
            using Consume = typename Queue::consume_operation;
            static Consume start(Queue & i_queue) { return i_queue.start_consume(); }
            static Consume try_start(Queue & i_queue) { return i_queue.try_start_consume(); }
            template <typename DURATION>
            static Consume try_start_for(Queue & i_queue, const DURATION & i_timeout)
            {
                return i_queue.try_start_consume_for(i_timeout);
            }
            template <typename TIME_POINT>
            static Consume try_start_until(Queue & i_queue, const TIME_POINT & i_deadline)
            {
                return i_queue.try_start_consume_until(i_deadline);
            }
        };

        template <typename QUEUE> struct Reentrant
        {
            using Queue   = QUEUE;
            using Consume = typename Queue::reentrant_consume_operation;
            static Consume start(Queue & i_queue) { return i_queue.start_reentrant_consume(); }
            static Consume try_start(Queue & i_queue)
            {
                return i_queue.try_start_reentrant_consume();
            }
            template <typename DURATION>
            static Consume try_start_for(Queue & i_queue, const DURATION & i_timeout)
            {
                return i_queue.try_start_reentrant_consume_for(i_timeout);
            }
            template <typename TIME_POINT>
            static Consume try_start_until(Queue & i_queue, const TIME_POINT & i_deadline)
            {
                return i_queue.try_start_reentrant_consume_until(i_deadline);
            }
        };

        template <typename CONSUME> void check_and_commit(CONSUME && i_consume, int i_expected)
        {
            DENSITY_TEST_ASSERT(i_consume && !i_consume.empty());
            DENSITY_TEST_ASSERT(i_consume.template element<int>() == i_expected);
            i_consume.commit();
            DENSITY_TEST_ASSERT(i_consume.empty());
        }

        /** If there is an element no function waits. After a timeout the mutex must be unlocked. */
        template <typename API> void single_thread_test()
        {
            using namespace std::chrono;
            typename API::Queue queue;

            for (int i = 0; i < 6; i++)
                queue.push(i);
            check_and_commit(API::start(queue), 0);
            check_and_commit(API::try_start_for(queue, s_watchdog), 1);
            check_and_commit(API::try_start_for(queue, seconds(-1)), 2);
            check_and_commit(API::try_start_until(queue, Clock::now() + s_watchdog), 3);
            check_and_commit(API::try_start_until(queue, Clock::now() - s_watchdog), 4);
            check_and_commit(API::try_start_until(queue, system_clock::now() + s_watchdog), 5);
            DENSITY_TEST_ASSERT(queue.empty());

            auto const start = Clock::now();
            DENSITY_TEST_ASSERT(API::try_start_for(queue, seconds(0)).empty());
            DENSITY_TEST_ASSERT(API::try_start_for(queue, seconds(-1)).empty());
            DENSITY_TEST_ASSERT(API::try_start_for(queue, (hours::min)()).empty());
            DENSITY_TEST_ASSERT(API::try_start_for(queue, (nanoseconds::min)()).empty());
            DENSITY_TEST_ASSERT(API::try_start_until(queue, start - seconds(1)).empty());
            DENSITY_TEST_ASSERT(Clock::now() - start < s_watchdog);

            // the wait must not be shorter than the timeout, for any type of duration
            auto const check_wait = [&queue](std::function<bool()> i_consume_is_empty, nanoseconds i_min) {
                auto const wait_start = Clock::now();
                DENSITY_TEST_ASSERT(i_consume_is_empty());
                DENSITY_TEST_ASSERT(Clock::now() - wait_start >= i_min);
                queue.push(42); // this would be a deadlock if the mutex was still locked
                check_and_commit(API::try_start(queue), 42);
            };
            check_wait(
              [&] { return API::try_start_for(queue, milliseconds(3)).empty(); }, milliseconds(3));
            check_wait(
              [&] { return API::try_start_for(queue, duration<double>(0.003)).empty(); },
              milliseconds(3));
            check_wait(
              [&] { return API::try_start_for(queue, duration<int64_t, std::pico>(1500)).empty(); },
              nanoseconds(1));
            check_wait(
              [&] {
                  return API::try_start_until(queue, Clock::now() + milliseconds(3)).empty();
              },
              milliseconds(3));
        }

        /** Executes i_waiter in a thread, and i_waker when it is presumably waiting */
        inline void wait_and_wake(
          const std::function<void()> & i_waiter, const std::function<void()> & i_waker)
        {
            std::thread waiter([&i_waiter] {
                WokenChecker checker;
                i_waiter();
            });
            std::this_thread::sleep_for(s_settle_time);
            i_waker();
            waiter.join(); // see also WokenChecker
        }

        /** i_put must put the integer 42 */
        template <typename API>
        void put_wakes(
          typename API::Queue & i_queue, const std::function<void(typename API::Queue &)> & i_put)
        {
            auto const check = [&](typename API::Consume i_consume) {
                check_and_commit(std::move(i_consume), 42);
            };
            wait_and_wake(
              [&] { check(API::try_start_for(i_queue, s_watchdog)); }, [&] { i_put(i_queue); });
            wait_and_wake(
              [&] { check(API::try_start_until(i_queue, Clock::now() + s_watchdog)); },
              [&] { i_put(i_queue); });
        }

        /** Every function that puts an element must wake a waiting thread */
        template <typename API> void put_wakes_test()
        {
            using Queue         = typename API::Queue;
            using Type          = typename Queue::runtime_type;
            static int s_source = 42;

            std::function<void(Queue &)> const puts[] = {
              [](Queue & q) { q.push(42); },
              [](Queue & q) { q.template emplace<int>(42); },
              [](Queue & q) { q.dyn_push_copy(Type::template make<int>(), &s_source); },
              [](Queue & q) { q.dyn_push_move(Type::template make<int>(), &s_source); },
              [](Queue & q) { q.start_push(42).commit(); },
              [](Queue & q) {
                  auto put = q.start_dyn_push(Type::template make<int>());
                  *static_cast<int *>(put.element_ptr()) = 42;
                  put.commit();
              },
              [](Queue & q) { q.reentrant_push(42); },
              [](Queue & q) { q.template reentrant_emplace<int>(42); },
              [](Queue & q) { q.reentrant_dyn_push_copy(Type::template make<int>(), &s_source); },
              [](Queue & q) { q.reentrant_dyn_push_move(Type::template make<int>(), &s_source); },
              [](Queue & q) { q.start_reentrant_push(42).commit(); }};

            Queue queue;
            for (auto & put : puts)
                put_wakes<API>(queue, put);

            // very long timeouts
            using namespace std::chrono;
            auto const push = [&] { queue.push(42); };
            wait_and_wake([&] { check_and_commit(API::start(queue), 42); }, push);
            wait_and_wake(
              [&] { check_and_commit(API::try_start_for(queue, (hours::max)()), 42); }, push);
            wait_and_wake(
              [&] { check_and_commit(API::try_start_for(queue, (nanoseconds::max)()), 42); }, push);
            wait_and_wake(
              [&] { check_and_commit(API::try_start_until(queue, system_clock::now() + hours(1)), 42); },
              push);
        }

        /** A thread must not be woken by an uncommitted or canceled put, and must be woken by its commit */
        template <typename API> void uncommitted_put_test()
        {
            typename API::Queue queue;
            auto                put = queue.start_reentrant_push(1);
            DENSITY_TEST_ASSERT(API::try_start_for(queue, milliseconds(3)).empty());
            queue.reentrant_push(2); // this element is available even if the first is not
            check_and_commit(API::try_start_for(queue, s_watchdog), 2);
            wait_and_wake(
              [&] { check_and_commit(API::try_start_for(queue, s_watchdog), 1); },
              [&] { put.commit(); });

            queue.start_push(3).cancel();
            queue.start_reentrant_push(3).cancel();
            DENSITY_TEST_ASSERT(API::try_start_for(queue, milliseconds(3)).empty());
        }

        /** A consumer waits for one element at a time, and every time the producer waits a bit more before putting it. So some
            puts are done when the consumer is about to sleep: this is the most difficult moment, because the producer may think
            that the consumer is not waiting, and the consumer may think that there are no elements.
            The test ends after i_count elements, or sooner if the threads are slow because the processors are busy.
            If i_cancel is true the producer, instead of putting the element at the right moment, cancels a consume. This
            requires a queue that supports multiple consumers. */
        template <typename API> void sleep_race_test(uint32_t i_count, bool i_cancel)
        {
            // every pair of threads has its own queue
            std::vector<std::thread> threads;
            for (size_t pair = 0; pair < (std::max)(thread_count() / 2, size_t(1)); pair++)
                threads.emplace_back([i_count, i_cancel] {
                    typename API::Queue   queue;
                    std::atomic<uint32_t> ready_count{0}, consumed_count{0};
                    std::atomic<bool>     is_last{false};
                    std::thread           consumer([&] {
                        bool exit = false;
                        for (uint32_t i = 0; !exit; i++)
                        {
                            while (ready_count == i)
                                std::this_thread::yield();
                            WokenChecker checker;
                            auto         consume = API::try_start_for(queue, s_watchdog);
                            DENSITY_TEST_ASSERT(consume && consume.template element<uint32_t>() == i);
                            consume.commit();
                            exit           = is_last;
                            consumed_count = i + 1;
                        }
                    });
                    auto const end_time = Clock::now() + std::chrono::milliseconds(100);
                    for (uint32_t i = 0; !is_last; i++)
                    {
                        is_last = i + 1 >= i_count || Clock::now() >= end_time;

                        typename API::Consume canceled_consume;
                        if (i_cancel)
                        {
                            queue.push(i);
                            canceled_consume = API::try_start(queue);
                        }
                        ready_count = i + 1;
                        for (std::atomic<uint32_t> spin{0}; spin < i % 150; spin++)
                        {
                        }
                        if (i_cancel)
                            canceled_consume.cancel();
                        else
                            queue.push(i);
                        while (consumed_count != i + 1)
                            std::this_thread::yield();
                    }
                    consumer.join();
                });
            for (auto & thread : threads)
                thread.join();
        }

        /** Waits for an element. The first thread that gets it cancels the consume, the second one commits it. */
        template <typename API>
        void cancel_or_commit(typename API::Queue & i_queue, std::atomic<int> & i_consume_count)
        {
            WokenChecker checker;
            auto         consume = API::try_start_for(i_queue, s_watchdog);
            DENSITY_TEST_ASSERT(!consume.empty());
            if (i_consume_count++ != 0)
                consume.commit();
            // otherwise the destructor cancels the consume
        }

        /** If a thread cancels a consume the element is available again, so another waiting thread must be woken */
        template <typename API, typename OTHER_API> void consume_cancel_wakes_test()
        {
            using Queue = typename API::Queue;
            for (int i = 0; i < 5; i++)
            {
                Queue            queue;
                std::atomic<int> consume_count{0};
                std::thread thread([&] { cancel_or_commit<API>(queue, consume_count); });
                std::thread other_thread([&] { cancel_or_commit<OTHER_API>(queue, consume_count); });
                std::this_thread::sleep_for(s_settle_time);
                queue.push(42);
                thread.join();
                other_thread.join();
                DENSITY_TEST_ASSERT(consume_count == 2 && queue.empty());
            }

            sleep_race_test<API>(4000, true);

            // the element is busy when the other thread begins to wait
            Queue queue;
            queue.push(42);
            auto consume = OTHER_API::try_start(queue);
            wait_and_wake(
              [&] { check_and_commit(API::try_start_for(queue, s_watchdog), 42); },
              [&] { consume.cancel(); });
        }

        /** When the thread that has consumed the last element destroys the queue, the producer must not access it anymore.
            This is detected mainly by the sanitizers. */
        template <typename API> void destroy_after_consume_test()
        {
            using Queue = typename API::Queue;
            for (int i = 0; i < 400; i++)
            {
                std::unique_ptr<Queue> queue(new Queue);
                auto const             queue_ptr = queue.get();
                std::atomic<bool>      ready{false};
                std::thread            consumer([&queue, &ready] {
                    ready = true;
                    check_and_commit(API::start(*queue), 42);
                    queue.reset();
                });

                // put when the consumer is about to consume, or already waiting
                while (!ready)
                    std::this_thread::yield();
                for (std::atomic<int> spin{0}; spin < i % 100; spin++)
                {
                }
                if (i % 2 == 0)
                    queue_ptr->push(42);
                else
                    queue_ptr->reentrant_push(42);
                consumer.join();
            }
        }

        /** The waiting threads must not use the processor */
        template <typename QUEUE> void no_busy_wait_test()
        {
#if defined(__linux__)
            QUEUE                    queue;
            std::vector<std::thread> threads;
            for (int i = 0; i < (QUEUE::concurrent_consumes ? 2 : 1); i++)
                threads.emplace_back([&queue, i] {
                    milliseconds const timeout{200};
                    DENSITY_TEST_ASSERT(
                      i == 0 ? queue.try_start_consume_for(timeout).empty()
                             : queue.try_start_reentrant_consume_for(timeout).empty());

                    // time of the processor used by this thread, that has done nothing else
                    timespec used;
                    DENSITY_TEST_ASSERT(clock_gettime(CLOCK_THREAD_CPUTIME_ID, &used) == 0);
                    DENSITY_TEST_ASSERT(used.tv_sec == 0 && used.tv_nsec < 20 * 1000 * 1000);
                });
            for (auto & thread : threads)
                thread.join();
#endif
        }

        struct Stop
        {
        };

        /** Consumes an element, or sometimes cancels the consume. Returns whether the thread must terminate. */
        template <typename CONSUME>
        bool consume_one(CONSUME && i_consume, std::vector<std::atomic<uint32_t>> & i_seen, uint32_t i_step)
        {
            if (!i_consume || i_step % 7 == 0)
                return false; // if it is not empty, the destructor of the consume cancels it

            bool const stop = i_consume.complete_type().template is<Stop>();
            if (!stop)
                i_seen[i_consume.template element<uint32_t>()]++;
            i_consume.commit();
            return stop;
        }

        /** Many threads put and consume, using and mixing all the kinds of wait. The producers are often slower than the
            consumers, so the queue is often empty. Every element must be consumed exactly once. */
        template <typename QUEUE>
        void stress_test(size_t i_producer_count, size_t i_consumer_count, uint32_t i_count_per_producer)
        {
            using Api          = NonReentrant<QUEUE>;
            using ReentrantApi = Reentrant<QUEUE>;

            QUEUE                              queue;
            std::vector<std::atomic<uint32_t>> seen(i_producer_count * i_count_per_producer);
            std::vector<std::thread>           producers, consumers;

            for (size_t producer = 0; producer < i_producer_count; producer++)
                producers.emplace_back([&, producer] {
                    // few pauses, because on Windows they last many milliseconds
                    uint32_t const pause_period = i_count_per_producer / 40;
                    for (uint32_t i = 0; i < i_count_per_producer; i++)
                    {
                        auto const value =
                          static_cast<uint32_t>(producer * i_count_per_producer + i);
                        if (i % 2 == 0)
                            queue.push(value);
                        else
                            queue.reentrant_push(value);
                        if (i % pause_period == 0)
                            std::this_thread::sleep_for(std::chrono::microseconds(20));
                    }
                });

            for (size_t consumer = 0; consumer < i_consumer_count; consumer++)
                consumers.emplace_back([&, consumer] {
                    bool stopped = false;
                    for (uint32_t i = static_cast<uint32_t>(consumer); !stopped; i++)
                    {
                        std::chrono::microseconds const timeout(i % 50);
                        switch (i % 6)
                        {
                        case 0:
                            stopped = consume_one(Api::start(queue), seen, i);
                            break;
                        case 1:
                            stopped = consume_one(ReentrantApi::start(queue), seen, i);
                            break;
                        case 2:
                            stopped = consume_one(Api::try_start_for(queue, timeout), seen, i);
                            break;
                        case 3:
                            stopped = consume_one(ReentrantApi::try_start_for(queue, timeout), seen, i);
                            break;
                        case 4:
                            stopped = consume_one(Api::try_start(queue), seen, i);
                            break;
                        default:
                            stopped = consume_one(
                              ReentrantApi::try_start_until(queue, Clock::now() + timeout), seen, i);
                            break;
                        }
                    }
                });

            for (auto & thread : producers)
                thread.join();
            for (size_t consumer = 0; consumer < i_consumer_count; consumer++)
                queue.push(Stop{});
            for (auto & thread : consumers)
                thread.join();
            DENSITY_TEST_ASSERT(queue.empty());
            for (auto & count : seen)
                DENSITY_TEST_ASSERT(count == 1);
        }

        struct FunctionNonReentrant
        {
            template <typename QUEUE, typename... PARAMS>
            static auto consume(QUEUE & i_queue, PARAMS... i_params)
              -> decltype(i_queue.consume(i_params...))
            {
                return i_queue.consume(i_params...);
            }
            template <typename QUEUE, typename... PARAMS>
            static auto try_for(QUEUE & i_queue, milliseconds i_timeout, PARAMS... i_params)
              -> decltype(i_queue.try_consume_for(i_timeout, i_params...))
            {
                return i_queue.try_consume_for(i_timeout, i_params...);
            }
            template <typename QUEUE, typename... PARAMS>
            static auto try_until(QUEUE & i_queue, Clock::time_point i_deadline, PARAMS... i_params)
              -> decltype(i_queue.try_consume_until(i_deadline, i_params...))
            {
                return i_queue.try_consume_until(i_deadline, i_params...);
            }
        };

        struct FunctionReentrant
        {
            template <typename QUEUE, typename... PARAMS>
            static auto consume(QUEUE & i_queue, PARAMS... i_params)
              -> decltype(i_queue.reentrant_consume(i_params...))
            {
                return i_queue.reentrant_consume(i_params...);
            }
            template <typename QUEUE, typename... PARAMS>
            static auto try_for(QUEUE & i_queue, milliseconds i_timeout, PARAMS... i_params)
              -> decltype(i_queue.try_reentrant_consume_for(i_timeout, i_params...))
            {
                return i_queue.try_reentrant_consume_for(i_timeout, i_params...);
            }
            template <typename QUEUE, typename... PARAMS>
            static auto try_until(QUEUE & i_queue, Clock::time_point i_deadline, PARAMS... i_params)
              -> decltype(i_queue.try_reentrant_consume_until(i_deadline, i_params...))
            {
                return i_queue.try_reentrant_consume_until(i_deadline, i_params...);
            }
        };

        /** FUNCTION_QUEUE is a template whose argument is the signature of the functions */
        template <typename API, template <typename> class FUNCTION_QUEUE> void function_queue_test()
        {
            // with a return value
            FUNCTION_QUEUE<int(int)> queue;
            for (int i = 1; i <= 3; i++)
                queue.push([i](int i_value) { return i_value * i; });
            auto const first_result = API::consume(queue, 10);
            DENSITY_TEST_ASSERT(first_result && *first_result == 10);
            auto const result = API::try_for(queue, s_watchdog, 10);
            DENSITY_TEST_ASSERT(result && *result == 20);
            auto const other_result = API::try_until(queue, Clock::now() + s_watchdog, 10);
            DENSITY_TEST_ASSERT(other_result && *other_result == 30);
            DENSITY_TEST_ASSERT(!API::try_for(queue, milliseconds(1), 10));
            DENSITY_TEST_ASSERT(!API::try_until(queue, Clock::now() + milliseconds(1), 10));

            // without a return value
            int                    count = 0;
            FUNCTION_QUEUE<void()> void_queue;
            for (int i = 0; i < 3; i++)
                void_queue.push([&count] { count++; });
            DENSITY_TEST_ASSERT(API::consume(void_queue));
            DENSITY_TEST_ASSERT(API::try_for(void_queue, s_watchdog));
            DENSITY_TEST_ASSERT(API::try_until(void_queue, Clock::now() + s_watchdog));
            DENSITY_TEST_ASSERT(!API::try_for(void_queue, milliseconds(1)));
            DENSITY_TEST_ASSERT(!API::try_until(void_queue, Clock::now() + milliseconds(1)));
            DENSITY_TEST_ASSERT(count == 3);

            // a function that throws remains in the queue, and the other waiting thread is woken
            FUNCTION_QUEUE<int()> throwing_queue;
            std::atomic<int>      call_count{0}, exception_count{0};
            auto const            consume = [&] {
                try
                {
                    auto const value = API::consume(throwing_queue);
                    DENSITY_TEST_ASSERT(value && *value == 42);
                }
                catch (const std::runtime_error &)
                {
                    exception_count++;
                }
            };
            std::thread thread(consume), other_thread(consume);
            std::this_thread::sleep_for(s_settle_time);
            throwing_queue.push([&call_count] {
                if (call_count++ == 0)
                    throw std::runtime_error("expected by the test");
                return 42;
            });
            thread.join();
            other_thread.join();
            DENSITY_TEST_ASSERT(call_count == 2 && exception_count == 1 && throwing_queue.empty());

            // when the queue is closed the functions that it contains are still executed
            void_queue.push([&count] { count++; });
            void_queue.close();
            queue.close();
            DENSITY_TEST_ASSERT(void_queue.is_closed() && queue.is_closed());
            DENSITY_TEST_ASSERT(API::consume(void_queue) && count == 4);
            DENSITY_TEST_ASSERT(!API::consume(void_queue) && !API::consume(queue, 1));
            WokenChecker checker;
            DENSITY_TEST_ASSERT(!API::try_for(void_queue, s_watchdog * 2));
            DENSITY_TEST_ASSERT(!API::try_until(queue, Clock::now() + s_watchdog * 2, 1));
        }

        /** A pool of threads that execute functions until the queue is closed. The functions push other functions. */
        template <template <typename> class FUNCTION_QUEUE>
        void function_queue_pool_test(size_t i_thread_count)
        {
            uint32_t const           count = 2000;
            FUNCTION_QUEUE<void()>   queue;
            std::atomic<uint32_t>    executed_count{0};
            std::vector<std::thread> threads;
            for (size_t i = 0; i < i_thread_count; i++)
                threads.emplace_back([&queue] {
                    while (queue.reentrant_consume())
                    {
                    }
                });

            for (uint32_t i = 0; i < count; i++)
                queue.push([&] {
                    queue.reentrant_push([&] {
                        // the last function stops all the threads
                        if (++executed_count == count)
                            queue.close();
                    });
                });
            for (auto & thread : threads)
                thread.join();
            DENSITY_TEST_ASSERT(executed_count == count && queue.empty());
        }

        /** If the queue is closed no function waits, but the elements are not lost */
        template <typename API> void close_test()
        {
            using Queue = typename API::Queue;

            {
                Queue queue;
                DENSITY_TEST_ASSERT(!queue.is_closed());
                for (int i = 0; i < 3; i++)
                    queue.push(i);
                queue.close();
                queue.close();
                DENSITY_TEST_ASSERT(queue.is_closed());

                WokenChecker checker;
                check_and_commit(API::start(queue), 0);
                check_and_commit(API::try_start_for(queue, s_watchdog * 2), 1);
                check_and_commit(API::try_start_until(queue, Clock::now() + s_watchdog * 2), 2);
                for (int i = 0; i < 2; i++)
                {
                    DENSITY_TEST_ASSERT(API::start(queue).empty());
                    DENSITY_TEST_ASSERT(API::try_start_for(queue, s_watchdog * 2).empty());
                    DENSITY_TEST_ASSERT(API::try_start_for(queue, (std::chrono::hours::max)()).empty());
                    DENSITY_TEST_ASSERT(
                      API::try_start_until(queue, Clock::now() + s_watchdog * 2).empty());
                    queue.push(3); // this would be a deadlock if the mutex was still locked
                    check_and_commit(API::start(queue), 3);
                }

                // only the elements are moved
                queue.push(4);
                Queue other_queue(std::move(queue));
                DENSITY_TEST_ASSERT(!other_queue.is_closed());
                check_and_commit(API::start(other_queue), 4);
                DENSITY_TEST_ASSERT(API::try_start_for(other_queue, milliseconds(1)).empty());
            }

            // close wakes a waiting thread, whatever function it is using
            for (int i = 0; i < 4; i++)
            {
                Queue queue;
                wait_and_wake(
                  [&] {
                      DENSITY_TEST_ASSERT(
                        (i == 0 ? API::start(queue)
                                : i == 1 ? API::try_start_for(queue, s_watchdog * 2)
                                         : i == 2 ? API::try_start_for(queue, (std::chrono::hours::max)())
                                                  : API::try_start_until(
                                                      queue, Clock::now() + s_watchdog * 2))
                          .empty());
                  },
                  [&] { queue.close(); });
            }

            // an uncommitted put does not prevent the consumers from terminating
            Queue queue;
            auto  put = queue.start_reentrant_push(1);
            wait_and_wake(
              [&] { DENSITY_TEST_ASSERT(API::start(queue).empty()); }, [&] { queue.close(); });
            put.commit();
            check_and_commit(API::start(queue), 1);
        }

        /** A producer puts some elements and closes the queue when the consumers are about to sleep, or are already sleeping. The
            consumers must get all the elements, and then terminate. */
        template <typename API> void close_race_test(size_t i_consumer_count, uint32_t i_count)
        {
            auto const end_time = Clock::now() + std::chrono::milliseconds(200);
            for (uint32_t i = 0; i < i_count && Clock::now() < end_time; i++)
            {
                typename API::Queue      queue;
                std::atomic<uint32_t>    consumed_count{0};
                std::atomic<size_t>      ready_count{0};
                std::vector<std::thread> consumers;
                for (size_t consumer = 0; consumer < i_consumer_count; consumer++)
                    consumers.emplace_back([&, consumer] {
                        ready_count++;
                        WokenChecker checker;
                        for (;;)
                        {
                            // if close doesn't wake this thread, WokenChecker detects it
                            auto consume = API::try_start_for(queue, s_watchdog * 2);
                            if (!consume)
                                break;
                            consume.commit();
                            consumed_count++;
                        }
                        DENSITY_TEST_ASSERT(queue.is_closed());
                    });
                while (ready_count != i_consumer_count)
                    std::this_thread::yield();
                uint32_t const element_count = i % 4;
                for (uint32_t element = 0; element < element_count; element++)
                    queue.push(element);
                for (std::atomic<uint32_t> spin{0}; spin < i % 150; spin++)
                {
                }
                queue.close();
                for (auto & consumer : consumers)
                    consumer.join();
                DENSITY_TEST_ASSERT(consumed_count == element_count && queue.empty());
            }
        }

        /** Tests that don't need more than one producer and one consumer */
        template <typename API> void common_tests()
        {
            single_thread_test<API>();
            put_wakes_test<API>();
            uncommitted_put_test<API>();
            sleep_race_test<API>(4000, false);
            close_test<API>();
            close_race_test<API>(1, 1000);
        }

        /** The consume of a thread is canceled after the queue has been closed */
        template <typename API, typename OTHER_API> void close_and_cancel_test()
        {
            typename API::Queue queue;
            queue.push(42);
            auto consume = OTHER_API::try_start(queue);
            wait_and_wake(
              [&] { DENSITY_TEST_ASSERT(API::start(queue).empty()); }, [&] { queue.close(); });
            consume.cancel();
            check_and_commit(API::start(queue), 42);
        }
    } // namespace wait_tests
} // namespace density_tests
