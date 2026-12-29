
//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2026.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

#include "queue_wait_tests.h"

//

#include "../test_framework/progress.h"
#include <density/lf_function_queue.h>
#include <density/lf_heter_queue.h>
#include <ostream>
#include <type_traits>
#include <utility>

namespace density_tests
{
    namespace
    {
        using namespace wait_tests;

        template <
          density::concurrency_cardinality PROD_CARDINALITY,
          density::concurrency_cardinality CONSUMER_CARDINALITY,
          density::consistency_model       CONSISTENCY_MODEL,
          density::waiting_support         WAITING_SUPPORT = density::waiting_enabled>
        using LfQueue = density::lf_heter_queue<
          RuntimeType,
          density::default_allocator,
          PROD_CARDINALITY,
          CONSUMER_CARDINALITY,
          CONSISTENCY_MODEL,
          WAITING_SUPPORT>;

        template <typename SIGNATURE>
        using LfFunctionQueue = density::lf_function_queue<
          SIGNATURE,
          density::default_allocator,
          density::function_standard_erasure,
          density::concurrency_multiple,
          density::concurrency_multiple,
          density::consistency_sequential,
          density::waiting_enabled>;

        /** Whether the functions that wait are available */
        template <typename QUEUE, typename = void> struct CanWait : std::false_type
        {
        };
        template <typename QUEUE>
        struct CanWait<
          QUEUE,
          decltype(static_cast<void>(std::declval<QUEUE &>().start_consume()))> : std::true_type
        {
        };

        /** The functions that wait are available only if the option is enabled. If it is disabled it must not have any cost. */
        template <
          density::concurrency_cardinality PROD_CARDINALITY,
          density::concurrency_cardinality CONSUMER_CARDINALITY,
          density::consistency_model       CONSISTENCY_MODEL>
        void option_test()
        {
            using namespace density;
            using Enabled = LfQueue<PROD_CARDINALITY, CONSUMER_CARDINALITY, CONSISTENCY_MODEL>;
            using Disabled =
              LfQueue<PROD_CARDINALITY, CONSUMER_CARDINALITY, CONSISTENCY_MODEL, waiting_disabled>;
            using Default = lf_heter_queue<
              RuntimeType,
              default_allocator,
              PROD_CARDINALITY,
              CONSUMER_CARDINALITY,
              CONSISTENCY_MODEL>;
            using Tail = density::detail::
              LFQueue_Tail<RuntimeType, default_allocator, PROD_CARDINALITY, CONSISTENCY_MODEL>;
            using Head = density::detail::
              LFQueue_Head<RuntimeType, default_allocator, CONSUMER_CARDINALITY, Tail>;

            static_assert(std::is_same<Default, Disabled>::value, "");
            static_assert(CanWait<Enabled>::value && Enabled::supports_waiting, "");
            static_assert(!CanWait<Disabled>::value && !Disabled::supports_waiting, "");
            static_assert(sizeof(Disabled) == sizeof(Head), "");
            static_assert(alignof(Disabled) == alignof(Head), "");
        }

        /** The functions whose name begins with try_ are only in the lock-free queue */
        template <typename API> void try_put_wakes_test()
        {
            using Queue         = typename API::Queue;
            using Type          = typename Queue::runtime_type;
            static int s_source = 42;

            // static, so the lambdas can use it with any compiler
            static constexpr auto blocking = density::progress_blocking;
            std::function<void(Queue &)> const puts[]   = {
              [](Queue & q) { DENSITY_TEST_ASSERT(q.try_push(blocking, 42)); },
              [](Queue & q) { DENSITY_TEST_ASSERT(q.template try_emplace<int>(blocking, 42)); },
              [](Queue & q) {
                  DENSITY_TEST_ASSERT(
                    q.try_dyn_push_copy(blocking, Type::template make<int>(), &s_source));
              },
              [](Queue & q) {
                  DENSITY_TEST_ASSERT(
                    q.try_dyn_push_move(blocking, Type::template make<int>(), &s_source));
              },
              [](Queue & q) { q.try_start_push(blocking, 42).commit(); },
              [](Queue & q) { DENSITY_TEST_ASSERT(q.try_reentrant_push(blocking, 42)); },
              [](Queue & q) {
                  DENSITY_TEST_ASSERT(q.template try_reentrant_emplace<int>(blocking, 42));
              },
              [](Queue & q) {
                  DENSITY_TEST_ASSERT(
                    q.try_reentrant_dyn_push_copy(blocking, Type::template make<int>(), &s_source));
              },
              [](Queue & q) {
                  DENSITY_TEST_ASSERT(
                    q.try_reentrant_dyn_push_move(blocking, Type::template make<int>(), &s_source));
              },
              [](Queue & q) { q.try_start_reentrant_push(blocking, 42).commit(); }};

            Queue queue;
            for (auto & put : puts)
                put_wakes<API>(queue, put);
        }

        /** If a non-empty consume is used to start another one, the first is canceled. So a thread waiting on the first queue
            must be woken. */
        template <typename QUEUE> void reused_consume_test()
        {
            QUEUE queue, other_queue;
            auto  waiter = [&queue] {
                check_and_commit(queue.try_start_consume_for(s_watchdog), 42);
            };

            queue.push(42);
            auto consume = queue.try_start_consume();
            wait_and_wake(waiter, [&] { other_queue.try_start_consume(consume); });

            queue.push(42);
            auto reentrant_consume = queue.try_start_reentrant_consume();
            wait_and_wake(
              waiter, [&] { other_queue.try_start_reentrant_consume(reentrant_consume); });

            queue.push(42);
            consume = queue.try_start_consume();
            wait_and_wake(waiter, [&] { consume = other_queue.try_start_consume(); });
            DENSITY_TEST_ASSERT(queue.empty());
        }

        /** Replacement for LFQueue_Head, that contains a number of elements, and can hide them to the consumers. With the
            actual queue this happens only for a very short time. */
        class MockHead
        {
          public:
            std::atomic<int>  m_element_count{0};
            std::atomic<bool> m_hidden{false};

            struct Allocation
            {
                MockHead * m_queue;
            };

            struct Consume
            {
                MockHead * m_queue   = nullptr;
                void *     m_control = nullptr;
                bool       m_empty   = true;

                bool empty() const noexcept { return m_empty; }

                void start_consume_impl(MockHead * i_queue) noexcept
                {
                    m_queue = i_queue;
                    int count = i_queue->m_element_count;
                    while (m_empty && !i_queue->m_hidden && count > 0)
                        m_empty = !i_queue->m_element_count.compare_exchange_weak(count, count - 1);
                }

                void cancel_consume_impl() noexcept { m_queue->m_element_count++; }
            };

            static void commit_put_impl(const Allocation & i_put) noexcept
            {
                i_put.m_queue->m_element_count++;
            }

            /* m_hidden can't be used here: it may have changed after start_consume_impl has failed, and the consumer would
                miss the element. The actual queue checks whether the tail is beyond the last block visited by the consumer. */
            bool has_hidden_elements(const void * /*i_last_block*/) const noexcept
            {
                return m_element_count > 0;
            }
        };

        class MockQueue
            : public density::detail::
                LFQueue_Waiting<density::default_allocator, MockHead, density::waiting_enabled>
        {
          public:
            using LFQueue_Waiting::close_impl;
            using LFQueue_Waiting::Consume;
            using MockHead::m_hidden;

            void put() { commit_put(this, Allocation{this}); }

            /** Returns whether an element was consumed */
            bool consume(std::chrono::milliseconds i_timeout)
            {
                Consume consume;
                return wait_consume_for(consume, i_timeout);
            }
        };

        /** An element is put when it can't be reached, because another thread is in the middle of a put. This other thread is
            not going to notify the consumers. */
        void hidden_element_test()
        {
            for (int i = 0; i < 5; i++)
            {
                MockQueue queue;
                wait_and_wake(
                  [&] { DENSITY_TEST_ASSERT(queue.consume(s_watchdog)); },
                  [&] {
                      queue.m_hidden = true;
                      queue.put();
                      std::this_thread::sleep_for(s_settle_time);
                      queue.m_hidden = false;
                  });
            }
        }

        /** Like hidden_element_test, but the thread that is notified gives up before reaching the element, that must be
            consumed by the other one. */
        void hidden_element_timeout_test()
        {
            for (int i = 0; i < 5; i++)
            {
                MockQueue   queue;
                std::thread impatient_consumer(
                  [&] { DENSITY_TEST_ASSERT(!queue.consume(s_settle_time * 8)); });
                std::this_thread::sleep_for(s_settle_time);
                wait_and_wake(
                  [&] { DENSITY_TEST_ASSERT(queue.consume(s_watchdog)); },
                  [&] {
                      queue.m_hidden = true;
                      queue.put(); // the first thread that has begun to wait is usually the first to be notified
                      impatient_consumer.join();
                      queue.m_hidden = false;
                  });
            }
        }

        /** The queue is closed when there is an element that can't be reached yet: it must not be lost */
        void hidden_element_close_test()
        {
            for (int i = 0; i < 5; i++)
            {
                MockQueue queue;
                queue.m_hidden = true;
                wait_and_wake(
                  [&] {
                      DENSITY_TEST_ASSERT(queue.consume(s_watchdog * 2));
                      DENSITY_TEST_ASSERT(!queue.consume(s_watchdog * 2));
                  },
                  [&] {
                      queue.put();
                      queue.close_impl();
                      std::this_thread::sleep_for(s_settle_time);
                      queue.m_hidden = false;
                  });
            }
        }

        template <typename QUEUE> void multiple_consumers_tests(std::true_type)
        {
            close_race_test<NonReentrant<QUEUE>>(4, 1000);
            close_race_test<Reentrant<QUEUE>>(4, 1000);
            close_and_cancel_test<NonReentrant<QUEUE>, Reentrant<QUEUE>>();
            close_and_cancel_test<Reentrant<QUEUE>, NonReentrant<QUEUE>>();
            consume_cancel_wakes_test<NonReentrant<QUEUE>, NonReentrant<QUEUE>>();
            consume_cancel_wakes_test<NonReentrant<QUEUE>, Reentrant<QUEUE>>();
            consume_cancel_wakes_test<Reentrant<QUEUE>, Reentrant<QUEUE>>();
            reused_consume_test<QUEUE>();
        }

        template <typename QUEUE> void multiple_consumers_tests(std::false_type) {}

        template <
          density::concurrency_cardinality PROD_CARDINALITY,
          density::concurrency_cardinality CONSUMER_CARDINALITY,
          density::consistency_model       CONSISTENCY_MODEL>
        void queue_tests()
        {
            option_test<PROD_CARDINALITY, CONSUMER_CARDINALITY, CONSISTENCY_MODEL>();

            using Queue = LfQueue<PROD_CARDINALITY, CONSUMER_CARDINALITY, CONSISTENCY_MODEL>;
            common_tests<NonReentrant<Queue>>();
            common_tests<Reentrant<Queue>>();
            try_put_wakes_test<NonReentrant<Queue>>();
            multiple_consumers_tests<Queue>(
              std::integral_constant<bool, Queue::concurrent_consumes>());
            no_busy_wait_test<Queue>();

            bool many_producers = Queue::concurrent_puts;
            bool many_consumers = Queue::concurrent_consumes;
            if (many_producers && many_consumers)
                stress_test<Queue>(thread_count() / 2, thread_count() / 2, 4000);
            if (many_consumers)
                stress_test<Queue>(1, thread_count() - 1, 20000);
            if (many_producers)
                stress_test<Queue>(thread_count() - 1, 1, 2000);
            stress_test<Queue>(1, 1, 20000);
        }
    } // namespace

    /** Tests for the functions of lf_heter_queue and lf_function_queue that wait for an element. */
    void lf_queue_wait_tests(std::ostream & i_ostream)
    {
        PrintScopeDuration dur(i_ostream, "lock-free queues wait tests");

        constexpr auto mult    = density::concurrency_multiple;
        constexpr auto single  = density::concurrency_single;
        constexpr auto seq_cst = density::consistency_sequential;
        constexpr auto relaxed = density::consistency_relaxed;

        queue_tests<mult, mult, seq_cst>();
        queue_tests<single, mult, seq_cst>();
        queue_tests<mult, single, seq_cst>();
        queue_tests<single, single, seq_cst>();

        queue_tests<mult, mult, relaxed>();
        queue_tests<single, mult, relaxed>();
        queue_tests<mult, single, relaxed>();
        queue_tests<single, single, relaxed>();

        hidden_element_test();
        hidden_element_timeout_test();
        hidden_element_close_test();

        function_queue_test<FunctionNonReentrant, LfFunctionQueue>();
        function_queue_test<FunctionReentrant, LfFunctionQueue>();
        function_queue_pool_test<LfFunctionQueue>(thread_count());
    }
} // namespace density_tests
