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
#include <density/conc_function_queue.h>
#include <density/conc_heter_queue.h>
#include <functional>
#include <ostream>
#include <thread>
#include <vector>

/* Tests for the bug 13 described in doc/thread_safety_fixes.md: some functions of the operations of conc_heter_queue
    accessed the queue without locking the mutex, or locked two mutexes at the same time. */
namespace density_tests
{
    namespace
    {
        using Queue = density::conc_heter_queue<>;

        std::chrono::milliseconds const s_wait_time{100};

        /** Executes a function in another thread while the mutex of the queue is locked, and returns whether the function
            was still waiting after s_wait_time. The queue must contain an element that is not being consumed. */
        bool waits_for_mutex(Queue & i_queue, const std::function<void()> & i_function)
        {
            // a non-reentrant consume keeps the mutex locked
            auto lock = i_queue.try_start_consume();
            DENSITY_TEST_ASSERT(!lock.empty());

            std::atomic<bool> completed{false};
            std::thread       thread([&] {
                i_function();
                completed = true;
            });
            std::this_thread::sleep_for(s_wait_time);
            bool const was_waiting = !completed;

            lock.cancel();
            thread.join();
            return was_waiting;
        }

        /** Checks the behavior of a reentrant consume used many times, and that it waits for the mutex. If the mutex is
            locked, but unlocked too early, only reentrant_stress_test can detect it. */
        void reused_reentrant_consume_test()
        {
            Queue queue;
            for (int i = 0; i < 4; i++)
                queue.push(i);

            Queue::reentrant_consume_operation consume;
            DENSITY_TEST_ASSERT(queue.try_start_reentrant_consume(consume));
            DENSITY_TEST_ASSERT(consume.element<int>() == 0);
            consume.commit();

            // consume is empty, but it has already been used with this queue
            DENSITY_TEST_ASSERT(
              waits_for_mutex(queue, [&] { queue.try_start_reentrant_consume(consume); }));
            DENSITY_TEST_ASSERT(!consume.empty() && consume.element<int>() == 1);

            // consume is not empty: it gets canceled, and then the same element is consumed again
            DENSITY_TEST_ASSERT(
              waits_for_mutex(queue, [&] { queue.try_start_reentrant_consume(consume); }));
            DENSITY_TEST_ASSERT(!consume.empty() && consume.element<int>() == 1);
            consume.commit();
        }

        /** While a consume is moving from a queue to another, only one of the two mutexes may be locked. Otherwise two
            threads moving in opposite directions deadlock. */
        void two_queues_test()
        {
            Queue first, second;
            first.push(1);
            second.push(2);

            Queue::reentrant_consume_operation consume;
            DENSITY_TEST_ASSERT(first.try_start_reentrant_consume(consume));

            auto        lock = second.try_start_consume();
            std::thread moving_thread([&] { second.try_start_reentrant_consume(consume); });
            std::this_thread::sleep_for(s_wait_time);

            // moving_thread is waiting for the mutex of second, and first must be usable
            std::atomic<bool> first_is_usable{false};
            std::thread       put_thread([&] {
                first.push(3);
                first_is_usable = true;
            });
            for (int i = 0; i < 1000 && !first_is_usable; i++)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            bool const result = first_is_usable;

            lock.cancel();
            moving_thread.join();
            put_thread.join();
            DENSITY_TEST_ASSERT(result);

            DENSITY_TEST_ASSERT(consume.queue() == &second && consume.element<int>() == 2);
            consume.commit();
            DENSITY_TEST_ASSERT(second.empty());

            // the consume of the element of first has been canceled
            for (int const expected : {1, 3})
            {
                DENSITY_TEST_ASSERT(first.try_start_reentrant_consume(consume));
                DENSITY_TEST_ASSERT(consume.element<int>() == expected);
                consume.commit();
            }
            DENSITY_TEST_ASSERT(first.empty());
        }

        /** An assignment ends the previous operation, so it must lock the mutex */
        void reentrant_move_assign_test()
        {
            Queue queue;
            for (int i = 0; i < 4; i++)
                queue.push(i);

            auto consume = queue.try_start_reentrant_consume();
            DENSITY_TEST_ASSERT(!consume.empty());
            DENSITY_TEST_ASSERT(
              waits_for_mutex(queue, [&] { consume = Queue::reentrant_consume_operation(); }));
            DENSITY_TEST_ASSERT(consume.empty());

            auto put = queue.start_reentrant_push(42);
            DENSITY_TEST_ASSERT(!put.empty());
            DENSITY_TEST_ASSERT(
              waits_for_mutex(queue, [&] { put = Queue::reentrant_put_transaction<int>(); }));
            DENSITY_TEST_ASSERT(put.empty());

            // the put has been canceled
            while (queue.try_start_reentrant_consume(consume))
            {
                DENSITY_TEST_ASSERT(consume.element<int>() != 42);
                consume.commit();
            }

            // an assignment between non-empty operations transfers the state
            Queue other;
            other.push(5);
            queue.push(6);
            consume            = queue.try_start_reentrant_consume();
            auto other_consume = other.try_start_reentrant_consume();
            consume            = std::move(other_consume);
            DENSITY_TEST_ASSERT(other_consume.empty() && consume.queue() == &other);
            DENSITY_TEST_ASSERT(consume.element<int>() == 5);
            consume.commit();
            DENSITY_TEST_ASSERT(other.empty());

            put            = queue.start_reentrant_push(7);
            auto other_put = other.start_reentrant_push(8);
            put            = std::move(other_put);
            DENSITY_TEST_ASSERT(other_put.empty() && put.queue() == &other);
            put.commit();
            DENSITY_TEST_ASSERT(other.try_start_consume().element<int>() == 8);
        }

        /** Element that calls a function when it is destroyed */
        class DestroyCallback
        {
            const std::function<void()> * m_function;

          public:
            explicit DestroyCallback(const std::function<void()> * i_function) : m_function(i_function)
            {
            }
            DestroyCallback(DestroyCallback && i_source) noexcept : m_function(i_source.m_function)
            {
                i_source.m_function = nullptr;
            }
            DestroyCallback & operator=(DestroyCallback &&) = delete;
            ~DestroyCallback()
            {
                if (m_function != nullptr)
                    (*m_function)();
            }
        };

        /** The assignment destroys the element of the previous operation: at that point the mutex must be still locked */
        void move_assign_test()
        {
            using CallbackQueue =
              density::conc_heter_queue<density::runtime_type<density::f_size, density::f_alignment, density::f_destroy>>;

            CallbackQueue               first, second;
            std::atomic<bool>           put_completed{false};
            std::thread                 put_thread;
            int                         destroy_count = 0;
            bool                        was_locked    = false;
            std::function<void()> const on_destroy    = [&] {
                destroy_count++;
                put_thread = std::thread([&] {
                    first.push(1);
                    put_completed = true;
                });
                std::this_thread::sleep_for(s_wait_time);
                was_locked = !put_completed;
            };

            first.emplace<DestroyCallback>(&on_destroy);
            second.push(2);
            {
                auto consume       = first.try_start_consume();
                auto other_consume = second.try_start_consume();
                consume            = std::move(other_consume);
                DENSITY_TEST_ASSERT(destroy_count == 1);
                DENSITY_TEST_ASSERT(was_locked);
                put_thread.join(); // the mutex of first has been unlocked
                DENSITY_TEST_ASSERT(other_consume.empty() && consume.element<int>() == 2);
                consume.commit();
            }
            DENSITY_TEST_ASSERT(second.empty());
            DENSITY_TEST_ASSERT(first.try_start_consume().element<int>() == 1);
        }

        void run_threads(const std::function<void(uint32_t)> & i_function, uint32_t i_thread_count)
        {
            std::vector<std::thread> threads;
            for (uint32_t index = 0; index < i_thread_count; index++)
                threads.emplace_back(i_function, index);
            for (auto & thread : threads)
                thread.join();
        }

        /** Many threads use one or two queues, each with a single reentrant consume. If i_overwrite is true the operations
            are replaced by an assignment when they are not empty. */
        void reentrant_stress_test(uint32_t i_queue_count, bool i_overwrite)
        {
            constexpr uint32_t                 thread_count = 4, count_per_thread = 20000;
            Queue                              queues[2];
            std::vector<std::atomic<uint32_t>> seen(thread_count * count_per_thread);

            run_threads(
              [&](uint32_t i_thread_index) {
                  Queue::reentrant_consume_operation         consume;
                  Queue::reentrant_put_transaction<uint32_t> put;
                  for (uint32_t i = 0; i < count_per_thread; i++)
                  {
                      auto &         queue = queues[(i + i_thread_index) % i_queue_count];
                      uint32_t const value = i * thread_count + i_thread_index;
                      if (i_overwrite)
                      {
                          put = queue.start_reentrant_push(value); // overwritten by the next assignment
                          put = queue.start_reentrant_push(value);
                          put.commit();
                          consume = queue.try_start_reentrant_consume();
                          if (consume)
                              seen[consume.element<uint32_t>()]++;
                      }
                      else
                      {
                          queue.reentrant_push(value);
                          if (queue.try_start_reentrant_consume(consume))
                          {
                              seen[consume.element<uint32_t>()]++;
                              consume.commit();
                          }
                      }
                  }
                  if (consume)
                      consume.commit();
              },
              thread_count);

            for (auto & queue : queues)
            {
                while (auto consume = queue.try_start_consume())
                {
                    seen[consume.element<uint32_t>()]++;
                    consume.commit();
                }
                DENSITY_TEST_ASSERT(queue.empty());
            }
            for (auto & count : seen)
                DENSITY_TEST_ASSERT(count == 1);
        }

        /** conc_function_queue uses the reentrant consumes of conc_heter_queue */
        void function_queue_stress_test()
        {
            constexpr uint32_t                   thread_count = 4, count_per_thread = 20000;
            density::conc_function_queue<void()> queue;
            std::vector<std::atomic<uint32_t>>   seen(thread_count * count_per_thread);

            run_threads(
              [&](uint32_t i_thread_index) {
                  density::conc_function_queue<void()>::reentrant_consume_operation consume;
                  for (uint32_t i = 0; i < count_per_thread; i++)
                  {
                      auto const count = &seen[i * thread_count + i_thread_index];
                      queue.reentrant_push([count] { ++*count; });
                      queue.try_reentrant_consume(consume);
                  }
              },
              thread_count);

            while (queue.try_consume())
            {
            }
            for (auto & count : seen)
                DENSITY_TEST_ASSERT(count == 1);
        }
    } // namespace

    void conc_heter_queue_regression_tests(std::ostream & i_ostream)
    {
        PrintScopeDuration dur(i_ostream, "concurrent heterogeneous queue regression tests");

        reused_reentrant_consume_test();
        two_queues_test();
        reentrant_move_assign_test();
        move_assign_test();
        for (uint32_t const queue_count : {1, 2})
        {
            reentrant_stress_test(queue_count, false);
            reentrant_stress_test(queue_count, true);
        }
        function_queue_stress_test();
    }

} // namespace density_tests
