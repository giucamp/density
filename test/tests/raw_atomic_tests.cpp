//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2026.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

#include "../test_framework/density_test_common.h"

//

#include "../test_framework/progress.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <density/raw_atomic.h>
#include <limits>
#include <ostream>
#include <string>
#include <thread>
#include <vector>

/* Tests for the raw atomics. The same tests are used for the implementation based on std::atomic_ref (C++20), and for the
    ones based on the intrinsics of the compiler. */
namespace density_tests
{
    namespace
    {
        using density::raw_atomic_compare_exchange_strong;
        using density::raw_atomic_compare_exchange_weak;
        using density::raw_atomic_load;
        using density::raw_atomic_store;

        constexpr auto relaxed = std::memory_order_relaxed;
        constexpr auto acquire = std::memory_order_acquire;
        constexpr auto release = std::memory_order_release;
        constexpr auto acq_rel = std::memory_order_acq_rel;
        constexpr auto seq_cst = std::memory_order_seq_cst;

        /** Results of the operations in a single thread. The initial value of the target must be i_a. */
        template <typename TYPE>
        void raw_atomic_single_thread_test_impl(TYPE * const target, TYPE i_a, TYPE i_b)
        {
            TYPE const * const const_target = target;

            // load and store
            DENSITY_TEST_ASSERT(raw_atomic_load(const_target) == i_a);
            raw_atomic_store(target, i_b);
            DENSITY_TEST_ASSERT(raw_atomic_load(target) == i_b);
            for (auto store_order : {relaxed, release, seq_cst})
            {
                for (auto load_order : {relaxed, acquire, seq_cst})
                {
                    raw_atomic_store(target, i_a, store_order);
                    DENSITY_TEST_ASSERT(raw_atomic_load(const_target, load_order) == i_a);
                    raw_atomic_store(target, i_b, store_order);
                    DENSITY_TEST_ASSERT(raw_atomic_load(const_target, load_order) == i_b);
                }
            }

            // compare exchange, with an order for the success and another for the failure. The target is i_b
            for (auto success : {relaxed, acquire, release, acq_rel, seq_cst})
            {
                for (auto failure : {relaxed, acquire, seq_cst})
                {
                    TYPE expected = i_a;
                    DENSITY_TEST_ASSERT(
                      !raw_atomic_compare_exchange_strong(target, &expected, i_a, success, failure));
                    DENSITY_TEST_ASSERT(expected == i_b && *target == i_b);
                    DENSITY_TEST_ASSERT(
                      raw_atomic_compare_exchange_strong(target, &expected, i_a, success, failure));
                    DENSITY_TEST_ASSERT(expected == i_b && *target == i_a);

                    expected = i_b;
                    DENSITY_TEST_ASSERT(
                      !raw_atomic_compare_exchange_weak(target, &expected, i_b, success, failure));
                    DENSITY_TEST_ASSERT(expected == i_a && *target == i_a);
                    while (!raw_atomic_compare_exchange_weak(target, &expected, i_b, success, failure))
                        DENSITY_TEST_ASSERT(expected == i_a && *target == i_a);
                    DENSITY_TEST_ASSERT(expected == i_a && *target == i_b);
                }
            }

            // compare exchange with a single order
            TYPE expected = i_a;
            DENSITY_TEST_ASSERT(!raw_atomic_compare_exchange_strong(target, &expected, i_a));
            DENSITY_TEST_ASSERT(expected == i_b);
            DENSITY_TEST_ASSERT(raw_atomic_compare_exchange_strong(target, &expected, i_a));
            DENSITY_TEST_ASSERT(*target == i_a);
            DENSITY_TEST_ASSERT(!raw_atomic_compare_exchange_weak(target, &expected, i_b));
            DENSITY_TEST_ASSERT(expected == i_a);
            while (!raw_atomic_compare_exchange_weak(target, &expected, i_b))
                DENSITY_TEST_ASSERT(expected == i_a);
            DENSITY_TEST_ASSERT(*target == i_b);
        }

        /** Tests two consecutive elements of an array, so that at least one of them has just the alignment of the type, and
            not a larger one. The other elements must not change. */
        template <typename TYPE> void raw_atomic_single_thread_test(TYPE i_a, TYPE i_b)
        {
            for (size_t target_index : {1, 2})
            {
                // on x86 msvc may align the 64-bit local variables only to 4 bytes, if it is not specified
                alignas(TYPE) TYPE vars[4] = {i_a, i_a, i_a, i_a};
                raw_atomic_single_thread_test_impl(&vars[target_index], i_a, i_b);
                for (size_t index = 0; index < 4; index++)
                    DENSITY_TEST_ASSERT(vars[index] == (index == target_index ? i_b : i_a));
            }
        }

        template <typename UINT> void raw_atomic_uint_test()
        {
            raw_atomic_single_thread_test<UINT>(0, 1);
            raw_atomic_single_thread_test<UINT>(
              (std::numeric_limits<UINT>::max)(), (std::numeric_limits<UINT>::max)() / 3);
        }

        /** Runs i_function(thread_index) in many threads */
        template <typename FUNCTION> void run_threads(size_t i_count, FUNCTION i_function)
        {
            std::vector<std::thread> threads;
            for (size_t index = 0; index < i_count; index++)
                threads.emplace_back([=] { i_function(index); });
            for (auto & thread : threads)
                thread.join();
        }

        /** Many threads increment the same variable: no increment must be lost */
        void raw_atomic_increment_test()
        {
            // static, because msvc in C++14 requires the lambda to capture the local constants
            static constexpr uintptr_t increments   = 20000;
            static constexpr size_t    thread_count = 4;

            uintptr_t         counter         = 0;
            uintptr_t * const counter_pointer = &counter;
            run_threads(thread_count, [counter_pointer](size_t i_thread_index) {
                for (uintptr_t i = 0; i < increments; i++)
                {
                    auto value = raw_atomic_load(counter_pointer, relaxed);
                    if (i_thread_index % 2 == 0)
                    {
                        while (!raw_atomic_compare_exchange_weak(
                          counter_pointer, &value, value + 1, relaxed, relaxed))
                        {
                        }
                    }
                    else
                    {
                        while (!raw_atomic_compare_exchange_strong(counter_pointer, &value, value + 1))
                        {
                        }
                    }
                }
            });
            DENSITY_TEST_ASSERT(counter == increments * thread_count);
        }

        /** A non-atomic variable is published with a release store, and read after an acquire load. The thread sanitizer
            reports a data race if they don't synchronize. */
        void raw_atomic_publish_test()
        {
            for (int iteration = 0; iteration < 200; iteration++)
            {
                struct
                {
                    uintptr_t m_ready = 0;
                    int       m_data  = 0;
                } shared;
                auto const shared_pointer = &shared;
                run_threads(2, [shared_pointer, iteration](size_t i_thread_index) {
                    if (i_thread_index == 0)
                    {
                        shared_pointer->m_data = iteration + 1;
                        raw_atomic_store(&shared_pointer->m_ready, uintptr_t(1), release);
                    }
                    else
                    {
                        while (raw_atomic_load(&shared_pointer->m_ready, acquire) == 0)
                            std::this_thread::yield();
                        DENSITY_TEST_ASSERT(shared_pointer->m_data == iteration + 1);
                    }
                });
            }
        }

        /** Two threads write a variable and then read the one of the other. With memory_order_seq_cst at least one of them
            must see the write of the other. */
        void raw_atomic_seq_cst_test()
        {
            struct Shared
            {
                alignas(64) uintptr_t m_vars[2][8]  = {}; // in different cache lines
                alignas(64) uintptr_t m_read[2]     = {};
                alignas(64) std::atomic<int> m_sync = {0};
                bool                         m_stop = false;
            };
            Shared shared;
            auto   shared_pointer = &shared;
            run_threads(2, [shared_pointer](size_t i_index) {
                // waits for the other thread
                auto const barrier = [shared_pointer](int i_target) {
                    shared_pointer->m_sync++;
                    for (int spins = 0; shared_pointer->m_sync.load() < i_target; spins++)
                    {
                        /* To detect an error the threads must leave the barrier together, so we don't yield immediately.
                            But we can't spin forever, because the other thread may not be running. */
                        if (spins > 2000)
                            std::this_thread::yield();
                    }
                };

                // if there are more threads than processors every barrier may be slow, so the duration is limited
                auto const end_time = std::chrono::steady_clock::now() + std::chrono::seconds(2);

                for (int iteration = 0; iteration < 20000; iteration++)
                {
                    if (i_index == 0 && std::chrono::steady_clock::now() > end_time)
                        shared_pointer->m_stop = true;

                    barrier(iteration * 6 + 2);
                    if (shared_pointer->m_stop)
                        break;
                    raw_atomic_store(&shared_pointer->m_vars[i_index][0], uintptr_t(1), seq_cst);
                    shared_pointer->m_read[i_index] =
                      raw_atomic_load(&shared_pointer->m_vars[1 - i_index][0], seq_cst);

                    barrier(iteration * 6 + 4);
                    DENSITY_TEST_ASSERT(
                      shared_pointer->m_read[0] != 0 || shared_pointer->m_read[1] != 0);

                    barrier(iteration * 6 + 6);
                    raw_atomic_store(&shared_pointer->m_vars[i_index][0], uintptr_t(0), relaxed);
                }
            });
        }

#if defined(DENSITY_RAW_ATOMIC_USE_ATOMIC_REF)

        /** A thread waits in a loop of relaxed loads for the write of another thread. If the load was not atomic the
            compiler could move it outside the loop, or remove the loop. This is not tested with the intrinsics, because
            the relaxed load for msvc has this problem. */
        void raw_atomic_relaxed_loop_test()
        {
            struct Shared
            {
                uintptr_t         m_stop    = 0;
                std::atomic<bool> m_waiting = {false};
                std::atomic<bool> m_written = {false};
            };
            Shared     shared;
            auto const shared_pointer = &shared;
            run_threads(2, [shared_pointer](size_t i_thread_index) {
                if (i_thread_index == 0)
                {
                    shared_pointer->m_waiting.store(true);
                    while (raw_atomic_load(&shared_pointer->m_stop, relaxed) == 0)
                    {
                    }
                    std::atomic_thread_fence(acquire);
                    DENSITY_TEST_ASSERT(shared_pointer->m_written.load(relaxed));
                }
                else
                {
                    while (!shared_pointer->m_waiting.load())
                        std::this_thread::yield();
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    shared_pointer->m_written.store(true, relaxed);
                    std::atomic_thread_fence(release);
                    raw_atomic_store(&shared_pointer->m_stop, uintptr_t(1), relaxed);
                }
            });
        }

        enum class SmallEnum : uint8_t
        {
            First,
            Second
        };

        struct TwoShorts
        {
            alignas(4) uint16_t m_first;
            uint16_t m_second;

            bool operator==(const TwoShorts & i_other) const
            {
                return m_first == i_other.m_first && m_second == i_other.m_second;
            }
        };

        struct Unaligned
        {
            char m_chars[4];
        };

        struct Large
        {
            uintptr_t m_words[8];
        };

        template <typename TYPE>
        concept HasRawAtomics = requires(TYPE * i_target, TYPE * i_expected, TYPE i_value)
        {
            raw_atomic_load(i_target);
            raw_atomic_store(i_target, i_value);
            raw_atomic_compare_exchange_strong(i_target, i_expected, i_value);
            raw_atomic_compare_exchange_weak(i_target, i_expected, i_value);
            raw_atomic_compare_exchange_strong(i_target, i_expected, i_value, seq_cst, seq_cst);
            raw_atomic_compare_exchange_weak(i_target, i_expected, i_value, seq_cst, seq_cst);
        };

        static_assert(HasRawAtomics<uintptr_t> && HasRawAtomics<uint32_t> && HasRawAtomics<uint8_t>);
        static_assert(HasRawAtomics<void *> && HasRawAtomics<bool> && HasRawAtomics<float>);
        static_assert(HasRawAtomics<SmallEnum> && HasRawAtomics<TwoShorts>);
        static_assert(!HasRawAtomics<Large>, "not lock-free");
        static_assert(!HasRawAtomics<Unaligned>, "requires more than the alignment of the type");
        static_assert(!HasRawAtomics<std::string>, "not trivially copyable");
        static_assert(!HasRawAtomics<const uintptr_t> && !HasRawAtomics<volatile uintptr_t>);

        void raw_atomic_cpp20_types_test()
        {
            raw_atomic_uint_test<uint8_t>();
            raw_atomic_uint_test<uint16_t>();
            raw_atomic_uint_test<uint32_t>();
            if constexpr (HasRawAtomics<uint64_t>)
                raw_atomic_uint_test<uint64_t>();
            raw_atomic_single_thread_test<int>(-1, 1);
            raw_atomic_single_thread_test<bool>(false, true);
            raw_atomic_single_thread_test<float>(0.5f, -2.f);
            raw_atomic_single_thread_test<SmallEnum>(SmallEnum::First, SmallEnum::Second);
            raw_atomic_single_thread_test<TwoShorts>({1, 2}, {1, 3});

            int vars[2] = {};
            raw_atomic_single_thread_test<int *>(&vars[0], &vars[1]);
            raw_atomic_single_thread_test<int *>(nullptr, &vars[1]);
        }
#endif
    } // namespace

    void raw_atomic_tests(std::ostream & i_ostream)
    {
        PrintScopeDuration dur(i_ostream, "raw atomic tests");

        raw_atomic_uint_test<uintptr_t>();
#if defined(_MSC_VER)
        raw_atomic_uint_test<uint32_t>();
#endif

        // the value may have a type convertible to the one of the variable
        uintptr_t var = 1;
        raw_atomic_store(&var, 0);
        DENSITY_TEST_ASSERT(var == 0);

        raw_atomic_increment_test();
        raw_atomic_publish_test();
        raw_atomic_seq_cst_test();

#if defined(DENSITY_RAW_ATOMIC_USE_ATOMIC_REF)
        i_ostream << "raw atomics: std::atomic_ref" << std::endl;
        raw_atomic_cpp20_types_test();
        raw_atomic_relaxed_loop_test();
#else
        i_ostream << "raw atomics: intrinsics of the compiler" << std::endl;
#endif
    }

} // namespace density_tests
