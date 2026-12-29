//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2026.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

#include "queue_wait_tests.h"

//

#include "../test_framework/progress.h"
#include <array>
#include <density/conc_function_queue.h>
#include <density/conc_heter_queue.h>
#include <density/default_allocator.h>
#include <functional>
#include <memory>
#include <ostream>
#include <stdexcept>
#include <string>

/* Tests for the functions of conc_heter_queue and conc_function_queue that take all the elements. */
namespace density_tests
{
    namespace
    {
        using namespace wait_tests;
        using Queue    = density::conc_heter_queue<RuntimeType>;
        using Elements = density::heter_queue<RuntimeType>;

        /** Allocator with a state, shared between the copies. A block or a page must be deallocated by an allocator with the same
            state of the one that has allocated it. */
        class StatefulAllocator : private density::default_allocator
        {
            using Base = density::default_allocator;

            struct State
            {
                std::atomic<int64_t> m_block_count{0}, m_page_count{0};
                ~State() { DENSITY_TEST_ASSERT(m_block_count == 0 && m_page_count == 0); }
            };
            std::shared_ptr<State> m_state = std::make_shared<State>();

          public:
            using Base::page_alignment;
            using Base::page_size;

            // not defaulted, because with the old compilers it would be deleted: std::make_shared is not noexcept
            StatefulAllocator() noexcept {}
            StatefulAllocator(const StatefulAllocator &) noexcept = default;
            StatefulAllocator & operator=(const StatefulAllocator &) noexcept = default;

            /* The source can't be used anymore, so a queue that is still used must not move its allocator */
            StatefulAllocator(StatefulAllocator && i_source) noexcept
                : m_state(std::move(i_source.m_state))
            {
            }

            void * allocate(size_t i_size, size_t i_alignment, size_t i_offset = 0)
            {
                auto const result = Base::allocate(i_size, i_alignment, i_offset);
                m_state->m_block_count++;
                return result;
            }

            void deallocate(
              void * i_block, size_t i_size, size_t i_alignment, size_t i_offset = 0) noexcept
            {
                m_state->m_block_count--;
                Base::deallocate(i_block, i_size, i_alignment, i_offset);
            }

            void * allocate_page()
            {
                auto const result = Base::allocate_page();
                m_state->m_page_count++;
                return result;
            }

            void deallocate_page(void * i_page) noexcept
            {
                m_state->m_page_count--;
                Base::deallocate_page(i_page);
            }

            friend void swap(StatefulAllocator & i_first, StatefulAllocator & i_second) noexcept
            {
                swap(i_first.m_state, i_second.m_state);
            }
        };

        /** Checks that an heter_queue contains some consecutive integers, and removes them */
        template <typename ELEMENTS> void check_elements(ELEMENTS i_elements, int i_first, int i_count)
        {
            for (int i = i_first; i < i_first + i_count; i++)
                check_and_commit(i_elements.try_start_consume(), i);
            DENSITY_TEST_ASSERT(i_elements.empty());
        }

        /** Every function that takes all the elements */
        template <typename QUEUE>
        std::vector<std::function<decltype(std::declval<QUEUE &>().try_take_all())(QUEUE &)>>
          take_functions()
        {
            return {[](QUEUE & q) { return q.try_take_all(); },
                    [](QUEUE & q) { return q.take_all(); },
                    [](QUEUE & q) { return q.try_take_all_for(s_watchdog * 2); },
                    [](QUEUE & q) { return q.try_take_all_for((std::chrono::hours::max)()); },
                    [](QUEUE & q) { return q.try_take_all_for(milliseconds(-1)); },
                    [](QUEUE & q) { return q.try_take_all_until(Clock::now() + s_watchdog * 2); },
                    [](QUEUE & q) { return q.try_take_all_until(Clock::now() - s_watchdog); }};
        }

        /** The elements must be moved without changing their address, even if they need many pages or are allocated outside
            the pages. The queue can be used again, or destroyed before the elements. */
        template <typename ALLOCATOR> void content_test()
        {
            using TestQueue    = density::conc_heter_queue<RuntimeType, ALLOCATOR>;
            using LargeElement = std::array<char, 100000>;

            for (auto const & take : take_functions<TestQueue>())
            {
                WokenChecker checker;
                auto         queue = std::unique_ptr<TestQueue>(new TestQueue);
                DENSITY_TEST_ASSERT(queue->try_take_all().empty());

                for (int repeat = 0; repeat < 3; repeat++)
                {
                    int const                   count = repeat == 0 ? 1 : 20000;
                    std::vector<const void *>   addresses;
                    std::vector<const double *> raw_blocks;
                    for (int i = 0; i < count; i++)
                    {
                        auto put = queue->start_push(std::to_string(i));
                        addresses.push_back(put.element_ptr());
                        double const values[] = {i + 1., i + 2.};
                        raw_blocks.push_back(put.raw_allocate_copy(values));
                        put.commit();
                    }
                    queue->push(LargeElement{{1, 2, 3}});

                    auto elements = take(*queue);
                    DENSITY_TEST_ASSERT(queue->empty() && queue->try_take_all().empty());
                    queue->push(std::string("this must not be found in elements"));
                    if (repeat == 2)
                        queue.reset();

                    for (int i = 0; i < count; i++)
                    {
                        auto consume = elements.try_start_consume();
                        DENSITY_TEST_ASSERT(consume.template element<std::string>() == std::to_string(i));
                        DENSITY_TEST_ASSERT(consume.element_ptr() == addresses[i]);
                        DENSITY_TEST_ASSERT(raw_blocks[i][0] == i + 1. && raw_blocks[i][1] == i + 2.);
                        consume.commit();
                    }
                    auto consume = elements.try_start_consume();
                    DENSITY_TEST_ASSERT(consume.template element<LargeElement>()[2] == 3);
                    consume.commit();
                    DENSITY_TEST_ASSERT(elements.empty());
                    if (queue != nullptr)
                    {
                        elements = queue->try_take_all();
                        // one element is not consumed: it is destroyed with the queue
                        DENSITY_TEST_ASSERT(!elements.empty() && queue->empty());
                    }
                }
            }
        }

        /** Nothing can be taken while a reentrant operation is in progress. i_start starts it and returns a function that ends
            it. When it ends there must be the integers from 0 to i_expected_count - 1. */
        void reentrant_operation_test(
          const std::function<std::function<void()>(Queue &)> & i_start, int i_expected_count)
        {
            auto const take = take_functions<Queue>();
            for (size_t i = 0; i < take.size(); i++)
            {
                Queue      queue;
                auto const end = i_start(queue);
                DENSITY_TEST_ASSERT(queue.try_take_all().empty());
                DENSITY_TEST_ASSERT(queue.try_take_all_for(milliseconds(1)).empty());
                if (i % 2 == 0)
                {
                    end();
                    if (i_expected_count > 0)
                        check_elements(take[i](queue), 0, i_expected_count);
                }
                else
                {
                    // the end of the operation must wake the waiting thread
                    wait_and_wake(
                      [&] {
                          if (i_expected_count > 0)
                              check_elements(take[i](queue), 0, i_expected_count);
                      },
                      end);
                }

                // no operation must be considered in progress anymore
                DENSITY_TEST_ASSERT(queue.empty());
                queue.push(0);
                check_elements(queue.try_take_all(), 0, 1);
            }
        }

        /** Calls reentrant_operation_test with every way to end a reentrant operation */
        void reentrant_operations_test()
        {
            using Put     = Queue::reentrant_put_transaction<int>;
            using Consume = Queue::reentrant_consume_operation;

            std::function<void(Put &)> const put_ends[] = {
              [](Put & i_put) { i_put.commit(); },
              [](Put & i_put) { i_put.cancel(); },
              [](Put & i_put) { i_put = Put(); },
              [](Put & i_put) { Put moved(std::move(i_put)); },
              [](Put & i_put) {
                  Queue::reentrant_put_transaction<> moved(std::move(i_put)), other;
                  swap(moved, other);
                  other.commit();
              }};
            for (size_t i = 0; i < 5; i++)
                reentrant_operation_test(
                  [&](Queue & i_queue) {
                      i_queue.push(0);
                      auto const put = std::make_shared<Put>(i_queue.start_reentrant_push(1));
                      return [put, &put_ends, i] { put_ends[i](*put); };
                  },
                  i == 0 || i == 4 ? 2 : 1);

            std::function<void(Consume &)> const consume_ends[] = {
              [](Consume & i_consume) { i_consume.commit(); },
              [](Consume & i_consume) { i_consume.commit_nodestroy(); }, // the elements are integers
              [](Consume & i_consume) { i_consume.cancel(); },
              [](Consume & i_consume) { i_consume = Consume(); },
              [](Consume & i_consume) { Consume moved(std::move(i_consume)); },
              [](Consume & i_consume) {
                  Queue other_queue;
                  DENSITY_TEST_ASSERT(!other_queue.try_start_reentrant_consume(i_consume));
              },
              [](Consume & i_consume) {
                  Queue other_queue;
                  other_queue.push(0);
                  DENSITY_TEST_ASSERT(other_queue.try_start_reentrant_consume(i_consume));
                  DENSITY_TEST_ASSERT(other_queue.try_take_all().empty());
                  i_consume.commit();
              }};
            for (size_t i = 0; i < 7; i++)
                reentrant_operation_test(
                  [&](Queue & i_queue) {
                      i_queue.push(i < 2 ? -1 : 0);
                      i_queue.push(i < 2 ? 0 : 1);
                      auto const consume =
                        std::make_shared<Consume>(i_queue.try_start_reentrant_consume());
                      return [consume, &consume_ends, i] { consume_ends[i](*consume); };
                  },
                  i < 2 ? 1 : 2);

            // the same object is used to start another consume on the same queue: it cancels the first one
            reentrant_operation_test(
              [&](Queue & i_queue) {
                  i_queue.push(-1);
                  i_queue.push(0);
                  auto const consume = std::make_shared<Consume>();
                  for (int i = 0; i < 3; i++)
                      DENSITY_TEST_ASSERT(i_queue.try_start_reentrant_consume(*consume));
                  return [consume] { consume->commit(); };
              },
              1);

            // functions that start an operation and fail, or that end it before returning
            Queue queue;
            DENSITY_TEST_ASSERT(queue.try_start_reentrant_consume().empty());
            DENSITY_TEST_ASSERT(queue.try_start_reentrant_consume_for(milliseconds(1)).empty());
            Consume consume;
            DENSITY_TEST_ASSERT(!queue.try_start_reentrant_consume(consume));
            struct Throwing
            {
                Throwing() = default; // required by RuntimeType
                explicit Throwing(int) { throw std::runtime_error("expected by the test"); }
            };
            try
            {
                queue.reentrant_emplace<Throwing>(1);
                DENSITY_TEST_ASSERT(false);
            }
            catch (const std::runtime_error &)
            {
            }
            queue.reentrant_push(-1);
            DENSITY_TEST_ASSERT(queue.try_reentrant_pop());
            queue.reentrant_push(-1);
            queue.reentrant_pop();
            queue.reentrant_push(0);
            check_elements(queue.try_take_all(), 0, 1);
        }

        /** A thread that waits for a single element, and one that waits for all of them. A reentrant operation prevents the
            latter from taking the elements, so the former must be woken in any case. */
        void mixed_waits_test()
        {
            for (int i = 0; i < 20; i++)
            {
                Queue queue;
                queue.push(-1);
                auto        operation = queue.try_start_reentrant_consume();
                std::thread taker([&] {
                    WokenChecker checker;
                    check_elements(queue.try_take_all_for(s_watchdog * 2), 43, 1);
                });
                std::thread consumer([&] {
                    WokenChecker checker;
                    check_and_commit(queue.try_start_consume_for(s_watchdog * 2), 42);
                });
                std::this_thread::sleep_for(s_settle_time);
                queue.push(42);
                consumer.join();
                queue.push(43);
                if (i % 2 == 0)
                    operation.commit();
                else
                {
                    // the canceled element is taken together with the other one
                    operation.element<int>() = 42;
                    auto other_operation     = queue.start_reentrant_push(44);
                    operation.commit();
                    other_operation.cancel();
                }
                taker.join();
                DENSITY_TEST_ASSERT(queue.empty());
            }
        }

        void close_take_all_test()
        {
            auto const take = take_functions<Queue>();
            for (size_t i = 1; i < take.size(); i++)
            {
                WokenChecker checker;
                Queue        queue;
                if (i <= 3) // these functions wait
                    wait_and_wake(
                      [&] { DENSITY_TEST_ASSERT(take[i](queue).empty()); }, [&] { queue.close(); });
                queue.close();
                DENSITY_TEST_ASSERT(take[i](queue).empty());
                queue.push(0);
                check_elements(take[i](queue), 0, 1);
                DENSITY_TEST_ASSERT(take[i](queue).empty());
            }

            /* If the queue is closed when it contains some elements but a reentrant operation is in progress, take_all must
                not return an empty queue, otherwise the elements would be lost. */
            Queue queue;
            queue.push(0);
            queue.push(1);
            auto operation = queue.try_start_reentrant_consume();
            queue.close();
            DENSITY_TEST_ASSERT(queue.try_take_all_for(milliseconds(1)).empty());
            wait_and_wake([&] { check_elements(queue.take_all(), 0, 2); }, [&] { operation.cancel(); });
        }

        /** Many threads put, and others consume the elements one by one or take them all. If there is only one consumer the order
            is checked too. */
        void take_all_stress_test(
          uint32_t i_producer_count, uint32_t i_taker_count, uint32_t i_consumer_count, uint32_t i_count)
        {
            Queue                              queue;
            std::vector<std::atomic<uint32_t>> seen(i_producer_count * i_count);
            std::vector<std::thread>           producers, consumers;

            for (uint32_t producer = 0; producer < i_producer_count; producer++)
                producers.emplace_back([&, producer] {
                    for (uint32_t i = 0; i < i_count; i++)
                    {
                        uint32_t const value = producer * i_count + i;
                        if (i % 3 == 0)
                            queue.reentrant_push(value);
                        else
                            queue.push(value);
                        if (i % (i_count / 40) == 0)
                            std::this_thread::sleep_for(std::chrono::microseconds(20));
                    }
                });

            for (uint32_t taker = 0; taker < i_taker_count; taker++)
                consumers.emplace_back([&, taker] {
                    std::vector<int64_t> last(i_producer_count, -1);
                    for (uint32_t i = taker;; i++)
                    {
                        std::chrono::microseconds const timeout(i % 50);
                        Elements                        elements =
                          i % 4 == 0
                            ? queue.take_all()
                            : i % 4 == 1 ? queue.try_take_all()
                                         : i % 4 == 2
                                             ? queue.try_take_all_for(timeout)
                                             : queue.try_take_all_until(Clock::now() + timeout);
                        if (i % 4 == 0 && elements.empty())
                            break;
                        while (auto consume = elements.try_start_consume())
                        {
                            auto const value = consume.element<uint32_t>();
                            seen[value]++;
                            DENSITY_TEST_ASSERT(last[value / i_count] < value);
                            last[value / i_count] = value;
                            consume.commit();
                        }
                    }
                });

            for (uint32_t consumer = 0; consumer < i_consumer_count; consumer++)
                consumers.emplace_back([&, consumer] {
                    for (uint32_t i = consumer;; i++)
                    {
                        if (i % 2 == 0)
                        {
                            auto consume = queue.start_consume();
                            if (!consume)
                                break;
                            seen[consume.element<uint32_t>()]++;
                            consume.commit();
                        }
                        else
                        {
                            auto consume = queue.start_reentrant_consume();
                            if (!consume)
                                break;
                            if (i % 5 == 0)
                                continue; // the destructor cancels the consume
                            seen[consume.element<uint32_t>()]++;
                            consume.commit();
                        }
                    }
                });

            for (auto & thread : producers)
                thread.join();
            queue.close();
            for (auto & thread : consumers)
                thread.join();

            /* A consume may have been canceled when the other consumers had already found the queue empty, but this is not
                possible if there are only takers. */
            auto remaining = queue.try_take_all();
            DENSITY_TEST_ASSERT(queue.empty() && (i_consumer_count > 0 || remaining.empty()));
            while (auto consume = remaining.try_start_consume())
            {
                seen[consume.element<uint32_t>()]++;
                consume.commit();
            }
            for (auto & count : seen)
                DENSITY_TEST_ASSERT(count == 1);
        }

        void function_take_all_test()
        {
            using FunctionQueue = density::conc_function_queue<int(int)>;
            for (auto const & take : take_functions<FunctionQueue>())
            {
                FunctionQueue queue;
                int           order = 0;
                for (int i = 0; i < 1000; i++)
                    queue.push([i, &order](int i_value) {
                        DENSITY_TEST_ASSERT(order++ == i);
                        return i_value * i;
                    });
                auto functions = take(queue);
                DENSITY_TEST_ASSERT(queue.empty());
                for (int i = 0; i < 1000; i++)
                {
                    auto const result = functions.try_consume(10);
                    DENSITY_TEST_ASSERT(result && *result == i * 10);
                }
                DENSITY_TEST_ASSERT(functions.empty() && !functions.try_consume(10));
            }

            // the functions that are not called are destroyed, unless the erasure doesn't allow it
            auto const shared = std::make_shared<int>(42);
            {
                density::conc_function_queue<void()> queue;
                queue.push([shared] {});
                auto const functions = queue.take_all();
                DENSITY_TEST_ASSERT(shared.use_count() == 2);
            }
            DENSITY_TEST_ASSERT(shared.use_count() == 1);

            density::conc_function_queue<
              void(),
              density::default_allocator,
              density::function_manual_clear>
                manual_queue;
            manual_queue.push([shared] {});
            auto functions = manual_queue.take_all();
            DENSITY_TEST_ASSERT(functions.try_consume() && functions.empty());
            DENSITY_TEST_ASSERT(shared.use_count() == 1);
        }
    } // namespace

    void conc_queue_take_all_tests(std::ostream & i_ostream)
    {
        PrintScopeDuration dur(i_ostream, "concurrent queues take all tests");

        content_test<density::default_allocator>();
        content_test<StatefulAllocator>();
        reentrant_operations_test();
        mixed_waits_test();
        close_take_all_test();
        function_take_all_test();

        auto const threads = static_cast<uint32_t>(thread_count());
        take_all_stress_test(threads - 1, 1, 0, 10000);
        take_all_stress_test(threads / 2, threads / 2, 0, 10000);
        take_all_stress_test(threads / 2, threads / 4, threads / 4, 10000);
        take_all_stress_test(1, 1, 1, 50000);
    }
} // namespace density_tests
