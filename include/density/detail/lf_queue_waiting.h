
//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2026.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <density/detail/wait_for.h>
#include <mutex>
#include <thread>

namespace density
{
    namespace detail
    {
        /** \internal Layer between LFQueue_Head and lf_heter_queue that allows the consumers to wait for an element.

            The functions that make an element available to the consumers must be called through this layer: they are commit_put
            and cancel_consume. If WAITING_SUPPORT is waiting_disabled this layer does nothing, and has no data members. */
        template <typename ALLOCATOR_TYPE, typename QUEUE_HEAD, waiting_support WAITING_SUPPORT>
        class LFQueue_Waiting;

        template <typename ALLOCATOR_TYPE, typename QUEUE_HEAD>
        class LFQueue_Waiting<ALLOCATOR_TYPE, QUEUE_HEAD, waiting_disabled> : protected QUEUE_HEAD
        {
          protected:
            using Allocation = typename QUEUE_HEAD::Allocation;
            using Consume    = typename QUEUE_HEAD::Consume;

            constexpr LFQueue_Waiting() noexcept {}

            constexpr LFQueue_Waiting(ALLOCATOR_TYPE && i_allocator) noexcept
                : QUEUE_HEAD(std::move(i_allocator))
            {
            }

            constexpr LFQueue_Waiting(const ALLOCATOR_TYPE & i_allocator) noexcept
                : QUEUE_HEAD(i_allocator)
            {
            }

            // this function is not required to be thread-safe
            friend void swap(LFQueue_Waiting & i_first, LFQueue_Waiting & i_second) noexcept
            {
                swap(static_cast<QUEUE_HEAD &>(i_first), static_cast<QUEUE_HEAD &>(i_second));
            }

            static void commit_put(LFQueue_Waiting * /*i_queue*/, const Allocation & i_put) noexcept
            {
                QUEUE_HEAD::commit_put_impl(i_put);
            }

            static void cancel_consume(Consume & i_consume) noexcept
            {
                i_consume.cancel_consume_impl();
            }
        };

        /** \internal Specialization that supports waiting.

            The mutex and the condition variable are used only if there is a waiting thread. The other threads just check
            m_waiting_count, after making an element available. No notification can be lost, because:

            - a consumer first increments m_waiting_count, and then looks for an element. A producer first makes an element
              available, and then reads m_waiting_count. All these operations are sequentially consistent (see
              enable_relaxed_atomics), so either the producer sees the waiting consumer, or the consumer sees the element.

            - if the producer sees the waiting consumer, but the consumer has not seen the element, the consumer has read
              m_notification_count before looking for the element. After the producer has incremented it, the consumer can't
              begin to sleep.

            - a notification may wake a consumer that began to look for an element after this notification. In this case the
              element had already been consumed by another thread, otherwise that consumer would have found it.

            In some cases an element is committed, but the consumers can't reach it yet: see has_hidden_elements. In this case
            the consumer that has been woken doesn't sleep until it can reach the element.

            When the queue is closed all the waiting threads are notified. After the notification they see m_closed, because it is
            set before incrementing m_notification_count. They read it before looking for an element, so if they don't find any
            element after having seen it, all the elements put before the call to close have already been consumed. */
        template <typename ALLOCATOR_TYPE, typename QUEUE_HEAD>
        class LFQueue_Waiting<ALLOCATOR_TYPE, QUEUE_HEAD, waiting_enabled> : protected QUEUE_HEAD
        {
          protected:
            using Allocation = typename QUEUE_HEAD::Allocation;
            using Consume    = typename QUEUE_HEAD::Consume;

            LFQueue_Waiting() noexcept {}

            LFQueue_Waiting(ALLOCATOR_TYPE && i_allocator) noexcept
                : QUEUE_HEAD(std::move(i_allocator))
            {
            }

            LFQueue_Waiting(const ALLOCATOR_TYPE & i_allocator) noexcept : QUEUE_HEAD(i_allocator)
            {
            }

            /* Like for the other functions that are not required to be thread-safe, no thread can be waiting during a move
                or a swap, so there is nothing to do with the data members. */
            LFQueue_Waiting(LFQueue_Waiting && i_source) noexcept
                : QUEUE_HEAD(static_cast<QUEUE_HEAD &&>(i_source))
            {
            }

            LFQueue_Waiting & operator=(LFQueue_Waiting && i_source) noexcept
            {
                swap(*this, i_source);
                return *this;
            }

            friend void swap(LFQueue_Waiting & i_first, LFQueue_Waiting & i_second) noexcept
            {
                swap(static_cast<QUEUE_HEAD &>(i_first), static_cast<QUEUE_HEAD &>(i_second));
            }

            ~LFQueue_Waiting()
            {
                DENSITY_ASSERT(m_waiting_count.load() == 0); // the queue can't be destroyed while a thread is waiting
            }

            static void commit_put(LFQueue_Waiting * i_queue, const Allocation & i_put) noexcept
            {
                QUEUE_HEAD::commit_put_impl(i_put);
                i_queue->notify_one();
            }

            static void cancel_consume(Consume & i_consume) noexcept
            {
                auto const queue = static_cast<LFQueue_Waiting *>(i_consume.m_queue);
                i_consume.cancel_consume_impl();
                queue->notify_one();
            }

            void close_impl() noexcept
            {
                m_closed.store(true);
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_notification_count++;
                }
                m_condition.notify_all();
            }

            bool is_closed_impl() const noexcept { return m_closed.load(); }

            /** Starts a consume, waiting until there is an element. i_consume must be empty. After the call it is still empty only
                if the queue is closed and has no elements. */
            void wait_consume(Consume & i_consume) noexcept
            {
                if (!try_consume(i_consume))
                    wait_consume_slow(i_consume, NoDeadline());
            }

            /** Like wait_consume, but gives up at the specified time. Returns whether i_consume is not empty. */
            template <typename CLOCK, typename DURATION>
            bool wait_consume_until(
              Consume &                                        i_consume,
              const std::chrono::time_point<CLOCK, DURATION> & i_deadline) noexcept
            {
                return try_consume(i_consume) ||
                       wait_consume_slow(i_consume, Deadline<CLOCK, DURATION>{i_deadline});
            }

            /** Like wait_consume, but gives up after the specified duration. Returns whether i_consume is not empty. */
            template <typename REP, typename PERIOD>
            bool wait_consume_for(
              Consume & i_consume, const std::chrono::duration<REP, PERIOD> & i_timeout) noexcept
            {
                using Clock = std::chrono::steady_clock;
                return try_consume(i_consume) || // so if there is an element the clock is not used
                       detail::wait_for(
                         i_timeout,
                         [] { return false; },
                         [&](Clock::time_point i_deadline) {
                             return wait_consume_slow(
                               i_consume, Deadline<Clock, Clock::duration>{i_deadline});
                         },
                         [&] { return wait_consume_slow(i_consume, NoDeadline()); });
            }

          private:
            struct NoDeadline
            {
                bool expired() const { return false; }

                template <typename PREDICATE>
                bool wait(
                  std::condition_variable &      i_condition,
                  std::unique_lock<std::mutex> & i_lock,
                  PREDICATE                      i_predicate) const
                {
                    i_condition.wait(i_lock, i_predicate);
                    return true;
                }
            };

            template <typename CLOCK, typename DURATION> struct Deadline
            {
                const std::chrono::time_point<CLOCK, DURATION> & m_time;

                bool expired() const { return CLOCK::now() >= m_time; }

                template <typename PREDICATE>
                bool wait(
                  std::condition_variable &      i_condition,
                  std::unique_lock<std::mutex> & i_lock,
                  PREDICATE                      i_predicate) const
                {
                    return i_condition.wait_until(i_lock, m_time, i_predicate);
                }
            };

            bool try_consume(Consume & i_consume) noexcept
            {
                i_consume.start_consume_impl(this);
                return !i_consume.empty();
            }

            /** Wakes a waiting thread, if any. Must be called every time that an element becomes available. */
            void notify_one() noexcept
            {
                if (m_waiting_count.load() != 0)
                    notify_one_slow();
            }

            DENSITY_NO_INLINE void notify_one_slow() noexcept
            {
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_notification_count++;
                }
                m_condition.notify_one();
            }

            /** Called when a first try has failed. Returns whether i_consume is not empty. */
            template <typename DEADLINE>
            DENSITY_NO_INLINE bool
              wait_consume_slow(Consume & i_consume, const DEADLINE & i_deadline) noexcept
            {
                if (i_deadline.expired())
                    return false;

                m_waiting_count++;
                bool expired = false, hidden_elements = false;
                for (;;)
                {
                    auto const notification_count = m_notification_count.load();
                    bool const closed             = m_closed.load();
                    if (try_consume(i_consume))
                        break;

                    hidden_elements = this->has_hidden_elements(i_consume.m_control);
                    if (expired || (closed && !hidden_elements))
                        break;

                    if (hidden_elements)
                    {
                        // another thread is between two instructions of a put
                        std::this_thread::yield();
                        expired = i_deadline.expired();
                    }
                    else
                    {
                        i_consume = Consume(); // unpins the page, that can be recycled during the wait

                        std::unique_lock<std::mutex> lock(m_mutex);
                        expired = !i_deadline.wait(m_condition, lock, [&] {
                            return m_notification_count.load() != notification_count;
                        });
                    }
                }
                m_waiting_count--;

                if (i_consume.empty() && hidden_elements)
                {
                    /* This thread may have been woken for an element that it couldn't reach before the deadline. Another
                        waiting thread must take care of it. */
                    notify_one();
                }
                return !i_consume.empty();
            }

          private:
            /** Number of threads waiting for an element. It is not in the same cache line of the data members of the queue,
                because it is read by every put. */
            alignas(destructive_interference_size) std::atomic<size_t> m_waiting_count{0};

            /** Number of notifications sent to the waiting threads. It is modified only when m_mutex is locked. */
            std::atomic<size_t> m_notification_count{0};

            /** Whether close_impl has been called */
            std::atomic<bool> m_closed{false};

            std::mutex              m_mutex;
            std::condition_variable m_condition;
        };

    } // namespace detail

} // namespace density
