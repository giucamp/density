
//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2018.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

#pragma once
#include <chrono>
#include <condition_variable>
#include <density/detail/wait_for.h>
#include <density/heter_queue.h>
#include <mutex>

namespace density
{
    namespace detail
    {
        /** \internal Mutex with a condition variable, used by conc_heter_queue. All the functions but lock require the mutex to be
            already locked by the calling thread. */
        class WaitableMutex
        {
          public:
            void lock() { m_mutex.lock(); }

            void unlock() noexcept { m_mutex.unlock(); }

            /** Wakes a waiting thread, if any. Must be called every time that an element becomes available, that is when a put
                is committed and when a consume is canceled. The mutex must be still locked, because once it is unlocked
                another thread may consume the element and destroy the queue. */
            void notify_one() noexcept
            {
                /* A thread that wants all the elements may be not able to take them, even if there is one. If it was the
                    only one to be woken, another thread that could consume the element would continue to sleep. */
                if (m_waiting_for_all_count != 0)
                    m_condition.notify_all();
                else if (m_waiting_count != 0)
                    m_condition.notify_one();
            }

            /** Wakes the threads waiting between begin_wait_for_all and end_wait_for_all, if any. */
            void notify_waiting_for_all() noexcept
            {
                if (m_waiting_for_all_count != 0)
                    m_condition.notify_all();
            }

            /** Wakes all the waiting threads. */
            void notify_all() noexcept { m_condition.notify_all(); }

            /** Must be called before waiting for something else than a single element. See notify_one. */
            void begin_wait_for_all() noexcept { m_waiting_for_all_count++; }

            void end_wait_for_all() noexcept { m_waiting_for_all_count--; }

            /** Invokes i_predicate until it returns true. Before every other try waits for a notification. Returns true. */
            template <typename PREDICATE> bool wait(PREDICATE i_predicate) noexcept
            {
                std::unique_lock<std::mutex> lock(m_mutex, std::adopt_lock);
                m_waiting_count++;
                m_condition.wait(lock, i_predicate);
                m_waiting_count--;
                lock.release();
                return true;
            }

            /** Like wait, but gives up at the specified time. Returns the last result of i_predicate. */
            template <typename CLOCK, typename DURATION, typename PREDICATE>
            bool wait_until(
              const std::chrono::time_point<CLOCK, DURATION> & i_deadline,
              PREDICATE                                        i_predicate) noexcept
            {
                std::unique_lock<std::mutex> lock(m_mutex, std::adopt_lock);
                m_waiting_count++;
                bool const result = m_condition.wait_until(lock, i_deadline, i_predicate);
                m_waiting_count--;
                lock.release();
                return result;
            }

            /** Like wait, but gives up after the specified duration. Returns the last result of i_predicate. */
            template <typename REP, typename PERIOD, typename PREDICATE>
            bool wait_for(
              const std::chrono::duration<REP, PERIOD> & i_timeout, PREDICATE i_predicate) noexcept
            {
                return detail::wait_for(
                  i_timeout,
                  i_predicate,
                  [&](std::chrono::steady_clock::time_point i_deadline) {
                      return wait_until(i_deadline, i_predicate);
                  },
                  [&] { return wait(i_predicate); });
            }

          private:
            std::mutex              m_mutex;
            size_t                  m_waiting_count         = 0;
            size_t                  m_waiting_for_all_count = 0; // these threads are also in m_waiting_count
            std::condition_variable m_condition; // the last, because it is used only by the waiting threads
        };
    } // namespace detail

    /** Class template implementing a concurrent heterogeneous FIFO pseudo-container.

        conc_heter_queue is a concurrent version of heter_queue, with a mutex embedded within.
        It allows different threads to put and consume elements concurrently without any external synchronization.

        @tparam RUNTIME_TYPE Runtime-type object used to store the actual complete type of each element.
                This type must satisfy the requirements of \ref RuntimeType_requirements "RuntimeType". The default is runtime_type.
        @tparam ALLOCATOR_TYPE Allocator type to be used. This type must satisfy the requirements of both \ref UntypedAllocator_requirements
                "UntypedAllocator" and \ref PagedAllocator_requirements "PagedAllocator". The default is density::default_allocator.

        \n <b>Thread safeness</b>: Put and consumes can be executed concurrently. Lifetime function can't.
        \n <b>Exception safeness</b>: Any function of conc_heter_queue is noexcept or provides the strong exception guarantee.


        Implementation and performance notes
        --------------------------
        conc_heter_queue is basically an heter_queue protected by an std::mutex to avoid data races.

        Non-reentrant operations keep the mutex locked during the whole operation (until the operation is
        canceled or committed). Reentrant operations minimize the durations of the locks: the mutex is locked once when
        the operation starts, and another time to commit or cancel the operation.

        Waiting for an element
        --------------------------
        try_start_consume and try_start_reentrant_consume never wait for an element: if the queue is empty they return an
        empty consume. These functions suspend the calling thread, without using the processor, until there is an element
        to consume:

        Non-reentrant                  | Reentrant                                | Wait
        -------------------------------|------------------------------------------|------------------------------------
        \ref start_consume             | \ref start_reentrant_consume             | until there is an element
        \ref try_start_consume_for     | \ref try_start_reentrant_consume_for     | at most for the specified duration
        \ref try_start_consume_until   | \ref try_start_reentrant_consume_until   | at most until the specified time

        - Every element wakes one of the waiting threads. The order in which they are woken is unspecified, and an element may
            be consumed by a thread that was not waiting. In this case the woken thread waits again.
        - \ref close ends the waits. After it has been called, these functions return an empty consume only if the queue is empty,
            and they do it without waiting. So a group of consumers can process all the elements and then terminate:

        \snippet conc_queue_examples.cpp conc_heter_queue close example 1

        - The queue must not be destroyed, moved or swapped while a thread is waiting.
        - If no thread is waiting, the additional cost of a put is a comparison.

        Taking all the elements
        --------------------------
        A consume locks the mutex once or twice for every element. A consumer that can process many elements at once should
        use \ref try_take_all or \ref take_all, that lock the mutex only once: in constant time they move all the elements to an
        heter_queue. Then the consumer can process them without locking anything, while the other threads use this queue.

        \snippet conc_queue_examples.cpp conc_heter_queue take_all example 1

        The elements that are being put or consumed by a reentrant operation can't be moved, so the elements can be taken only
        when no reentrant operation is in progress. */
    template <typename RUNTIME_TYPE = runtime_type<>, typename ALLOCATOR_TYPE = default_allocator>
    class conc_heter_queue
    {
        using InnerQueue = heter_queue<RUNTIME_TYPE, ALLOCATOR_TYPE>;

        /** This type is used to make some functions of the inner classes accessible only by the queue */
        enum class PrivateType
        {
        };

      public:
        /** Whether multiple threads can do put operations on the same queue without any further synchronization. */
        static constexpr bool concurrent_puts = true;

        /** Whether multiple threads can do consume operations on the same queue without any further synchronization. */
        static constexpr bool concurrent_consumes = true;

        /** Whether puts and consumes can be done concurrently without any further synchronization. In any case unsynchronized concurrency is
            constrained by concurrent_puts and concurrent_consumes. */
        static constexpr bool concurrent_put_consumes = true;

        /** Whether this queue is sequential consistent. */
        static constexpr bool is_seq_cst = true;

        /** Minimum guaranteed alignment for every element. The actual alignment of an element may be stricter
            if the type requires it. */
        constexpr static size_t min_alignment = InnerQueue::min_alignment;

        using runtime_type    = RUNTIME_TYPE;
        using value_type      = std::pair<const runtime_type &, void * const>;
        using allocator_type  = ALLOCATOR_TYPE;
        using pointer         = value_type *;
        using const_pointer   = const value_type *;
        using reference       = value_type;
        using const_reference = const value_type &;
        using size_type       = std::size_t;
        using difference_type = std::ptrdiff_t;

        class iterator;
        class const_iterator;

        /** Default constructor. The allocator is default-constructed.

            <b>Complexity</b>: constant.
            \n <b>Throws</b>: nothing.
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).
            \n <i>Implementation notes</i>:
                This constructor does not allocate memory and never throws.

        \snippet conc_queue_examples.cpp conc_heter_queue default_construct example 1 */
        conc_heter_queue() noexcept
        {
            /* Not defaulted, because in Visual Studio 2017 the constructor of std::condition_variable is not noexcept, so the
                default constructor would be deleted. */
        }

        /** Constructor with allocator parameter. The allocator is copy-constructed.
            @param i_source_allocator source used to copy-construct the allocator.

            <b>Complexity</b>: constant.
            \n <b>Throws</b>: whatever the copy constructor of the allocator throws.
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).
            \n <i>Implementation notes</i>:
                This constructor does not allocate memory. It throws anything the copy constructor of the allocator throws.

            \snippet conc_queue_examples.cpp conc_heter_queue construct_copy_alloc example 1 */
        constexpr explicit conc_heter_queue(const ALLOCATOR_TYPE & i_source_allocator) noexcept
            : m_queue(i_source_allocator)
        {
        }

        /** Constructor with allocator parameter. The allocator is move-constructed.
            @param i_source_allocator source used to move-construct the allocator.

            <b>Complexity</b>: constant.
            \n <b>Throws</b>: whatever the move constructor of the allocator throws.
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).
            \n <i>Implementation notes</i>:
                This constructor does not allocate memory. It throws anything the move constructor of the allocator throws.

        \snippet conc_queue_examples.cpp conc_heter_queue construct_move_alloc example 1 */
        constexpr explicit conc_heter_queue(ALLOCATOR_TYPE && i_source_allocator) noexcept
            : m_queue(std::move(i_source_allocator))
        {
        }

        /** Move constructor. The allocator is move-constructed from the one of the source.
                @param i_source source to move the elements from. After the call the source is left in some valid but indeterminate state.

            <b>Complexity</b>: constant.
            \n <b>Throws</b>: nothing.
            \n <i>Implementation notes</i>:
                - After the call the source is left empty.

        \snippet conc_queue_examples.cpp conc_heter_queue move_construct example 1 */
        conc_heter_queue(conc_heter_queue && i_source) noexcept
            : m_queue(std::move(i_source.m_queue))
        {
        }

        /** Move assignment. The allocator is move-assigned from the one of the source.
                @param i_source source to move the elements from. After the call the source is left in some valid but indeterminate state.

            <b>Complexity</b>: Unspecified.
            \n <b>Effects on iterators</b>: Any iterator pointing to this queue or to the source queue is invalidated.
            \n <b>Throws</b>: Nothing.

            \n <i>Implementation notes</i>:
                - After the call the source is left empty.
                - The complexity is linear in the number of elements in this queue.

        \snippet conc_queue_examples.cpp conc_heter_queue move_assign example 1 */
        conc_heter_queue & operator=(conc_heter_queue && i_source) noexcept
        {
            m_queue = std::move(i_source.m_queue);
            return *this;
        }

        /** Returns a copy of the allocator

            \snippet conc_queue_examples.cpp conc_heter_queue get_allocator example 1 */
        allocator_type
          get_allocator() noexcept(std::is_nothrow_copy_constructible<allocator_type>::value)
        {
            return m_queue.get_allocator();
        }

        /** Returns a reference to the allocator

            \snippet conc_queue_examples.cpp conc_heter_queue get_allocator_ref example 1 */
        allocator_type & get_allocator_ref() noexcept { return m_queue.get_allocator_ref(); }

        /** Returns a const reference to the allocator

        \snippet conc_queue_examples.cpp conc_heter_queue get_allocator_ref example 2 */
        const allocator_type & get_allocator_ref() const noexcept
        {
            return m_queue.get_allocator_ref();
        }

        /** Swaps two queues.

        \snippet conc_queue_examples.cpp conc_heter_queue swap example 1 */
        friend void swap(
          conc_heter_queue<RUNTIME_TYPE, ALLOCATOR_TYPE> & i_first,
          conc_heter_queue<RUNTIME_TYPE, ALLOCATOR_TYPE> & i_second) noexcept
        {
            swap(i_first.m_queue, i_second.m_queue);
        }

        /** Destructor.

            <b>Complexity</b>: linear.
            \n <b>Effects on iterators</b>: any iterator pointing to this queue is invalidated.
            \n <b>Throws</b>: Nothing. */
        ~conc_heter_queue() = default;

        /** Returns whether the queue contains no elements.

            <b>Complexity</b>: Unspecified.
            \n <b>Throws</b>: Nothing.

        \snippet conc_queue_examples.cpp conc_heter_queue empty example 1 */
        bool empty() const noexcept
        {
            std::lock_guard<detail::WaitableMutex> lock(m_mutex);
            return m_queue.empty();
        }

        /** Deletes all the elements in the queue.

            <b>Complexity</b>: linear.
            \n <b>Effects on iterators</b>: any iterator is invalidated
            \n <b>Throws</b>: Nothing.

        \snippet conc_queue_examples.cpp conc_heter_queue clear example 1 */
        void clear() noexcept
        {
            std::lock_guard<detail::WaitableMutex> lock(m_mutex);
            m_queue.clear();
        }

        /** Closes the queue: from now on no function waits for an element.

            - The threads that are waiting are woken. If there is no element for them, they get an empty result.
            - The elements that are in the queue are not lost. The functions that wait return an empty result only if the queue
                is empty, so the consumers can process all the remaining elements before terminating.
            - The puts are still allowed, but nothing guarantees that there is still a consumer. The same applies to an element
                that becomes available again because its consume is canceled.
            - A closed queue can't be opened again. The other functions work as usual. If the queue is moved or swapped, only
                the elements are transferred, and not the fact of being closed.

            This function can be called by any thread, even many times.

            <b>Complexity</b>: constant.
            \n <b>Throws</b>: Nothing.

        \snippet conc_queue_examples.cpp conc_heter_queue close example 1 */
        void close() noexcept
        {
            std::lock_guard<detail::WaitableMutex> lock(m_mutex);
            m_closed = true;
            m_mutex.notify_all();
        }

        /** Returns whether \ref close has been called.

            \n <b>Throws</b>: Nothing. */
        bool is_closed() const noexcept
        {
            std::lock_guard<detail::WaitableMutex> lock(m_mutex);
            return m_closed;
        }

        /** Takes all the elements, without waiting.
            @return an heter_queue containing all the elements that were in this queue, in the same order. It is empty if this
                queue was empty, or if a reentrant operation is in progress.

            The mutex is locked only once, for a short and constant time. The elements are not moved in memory, so their addresses
            don't change. The allocator of the returned queue is a copy of the one of this queue.

            The reentrant puts and consumes that have been started, but not committed or canceled yet, are bound to this queue. While
            there is at least one of them, in any thread, this function returns an empty queue and has no effect. A consumer that
            uses try_take_all periodically will find the elements the next time. Otherwise use take_all, that waits.

            \pre The behavior is undefined if this thread has a pending non-reentrant operation on this queue.

            <b>Complexity</b>: constant.
            \n <b>Effects on iterators</b>: any iterator is invalidated
            \n <b>Throws</b>: nothing, if the copy constructor of the allocator doesn't.

            \snippet conc_queue_examples.cpp conc_heter_queue try_take_all example 1 */
        heter_queue<RUNTIME_TYPE, ALLOCATOR_TYPE>
          try_take_all() noexcept(std::is_nothrow_copy_constructible<allocator_type>::value)
        {
            std::lock_guard<detail::WaitableMutex> lock(m_mutex);
            InnerQueue                             elements(m_queue.get_allocator_ref());
            take_all_impl(elements);
            return elements;
        }

        /** Takes all the elements, waiting until there is at least one and no reentrant operation is in progress.
            @return an heter_queue containing all the elements that were in this queue, in the same order. It is empty only if this
                queue is empty and \ref close has been called.

            See try_take_all for the details. If the other threads always have a reentrant operation in progress, this function may
            wait for a long time.

            \pre The behavior is undefined if this thread has a pending operation on this queue, reentrant or not.

            \n <b>Throws</b>: nothing, if the copy constructor of the allocator doesn't.

            \snippet conc_queue_examples.cpp conc_heter_queue take_all example 1 */
        heter_queue<RUNTIME_TYPE, ALLOCATOR_TYPE>
          take_all() noexcept(std::is_nothrow_copy_constructible<allocator_type>::value)
        {
            std::lock_guard<detail::WaitableMutex> lock(m_mutex);
            InnerQueue                             elements(m_queue.get_allocator_ref());
            m_mutex.begin_wait_for_all();
            m_mutex.wait([&] { return take_all_impl(elements); });
            m_mutex.end_wait_for_all();
            return elements;
        }

        /** Like take_all, but waits at most for the specified duration.
            @param i_timeout maximum duration of the wait. If it is zero or negative this function does not wait.
            @return an heter_queue containing all the elements. It is empty if they could not be taken before the timeout, or
                before the queue was closed.

            See take_all for the preconditions.

            \n <b>Throws</b>: nothing, if the copy constructor of the allocator doesn't.

            \snippet conc_queue_examples.cpp conc_heter_queue try_take_all_for example 1 */
        template <typename REP, typename PERIOD>
        heter_queue<RUNTIME_TYPE, ALLOCATOR_TYPE>
          try_take_all_for(const std::chrono::duration<REP, PERIOD> & i_timeout) noexcept(
            std::is_nothrow_copy_constructible<allocator_type>::value)
        {
            std::lock_guard<detail::WaitableMutex> lock(m_mutex);
            InnerQueue                             elements(m_queue.get_allocator_ref());
            m_mutex.begin_wait_for_all();
            m_mutex.wait_for(i_timeout, [&] { return take_all_impl(elements); });
            m_mutex.end_wait_for_all();
            return elements;
        }

        /** Like take_all, but waits at most until the specified time.
            @param i_deadline time after which this function stops waiting. If it is in the past this function does not wait.
            @return an heter_queue containing all the elements. It is empty if they could not be taken before i_deadline, or
                before the queue was closed.

            See take_all for the preconditions.

            \n <b>Throws</b>: nothing, if the copy constructor of the allocator doesn't.

            \snippet conc_queue_examples.cpp conc_heter_queue try_take_all_until example 1 */
        template <typename CLOCK, typename DURATION>
        heter_queue<RUNTIME_TYPE, ALLOCATOR_TYPE> try_take_all_until(
          const std::chrono::time_point<CLOCK, DURATION> &
            i_deadline) noexcept(std::is_nothrow_copy_constructible<allocator_type>::value)
        {
            std::lock_guard<detail::WaitableMutex> lock(m_mutex);
            InnerQueue                             elements(m_queue.get_allocator_ref());
            m_mutex.begin_wait_for_all();
            m_mutex.wait_until(i_deadline, [&] { return take_all_impl(elements); });
            m_mutex.end_wait_for_all();
            return elements;
        }

        /** Move-only class template that can be bound to a put transaction, otherwise it's empty.

            @tparam ELEMENT_COMPLETE_TYPE Complete type of elements that can be handled by a transaction, or void.
                ELEMENT_COMPLETE_TYPE must decay to itself (it can't be cv-qualified).

            Transactional put functions on conc_heter_queue return a non-empty put_transaction that can be
            used to allocate raw memory in the queue, inspect or alter the element while it is still not observable
            in the queue, and commit or cancel the push.

            A put_transaction is empty when:
                - it is default constructed
                - it is used as source for a move construction or move assignment
                - after a cancel or a commit

            Calling \ref put_transaction::raw_allocate "raw_allocate", \ref put_transaction::raw_allocate_copy "raw_allocate_copy",
            \ref put_transaction::commit "commit", \ref put_transaction::cancel "cancel", \ref put_transaction::element_ptr "element_ptr",
            \ref put_transaction::element "element" or \ref put_transaction::complete_type "complete_type" on an empty put_transaction
            triggers undefined behavior.

            A void put_transaction can be move constructed/assigned from any put_transaction. A typed put_transaction
            can be move constructed/assigned only from a put_transaction with the same ELEMENT_COMPLETE_TYPE. */
        template <typename ELEMENT_COMPLETE_TYPE = void> class put_transaction
        {
            static_assert(
              std::is_same<
                ELEMENT_COMPLETE_TYPE,
                typename std::decay<ELEMENT_COMPLETE_TYPE>::type>::value,
              "");

          public:
            /** Constructs an empty put transaction */
            put_transaction() noexcept = default;

            /** Copy construction is not allowed.

            \snippet conc_queue_examples.cpp conc_heter_queue put_transaction copy_construct example 1 */
            put_transaction(const put_transaction &) = delete;

            /** Copy assignment is not allowed.

            \snippet conc_queue_examples.cpp conc_heter_queue put_transaction copy_assign example 1 */
            put_transaction & operator=(const put_transaction &) = delete;

            /** Move constructs a put_transaction, transferring the state from the source.
                    @param i_source source to move from. It becomes empty after the call.


            \snippet conc_queue_examples.cpp conc_heter_queue put_transaction move_construct example 1

            \snippet conc_queue_examples.cpp conc_heter_queue put_transaction move_construct example 2 */
            template <
              typename OTHERTYPE,
              typename = typename std::enable_if<
                std::is_same<OTHERTYPE, ELEMENT_COMPLETE_TYPE>::value ||
                std::is_void<ELEMENT_COMPLETE_TYPE>::value>::type>
            put_transaction(put_transaction<OTHERTYPE> && i_source) noexcept
                : m_lock(std::move(i_source.m_lock)),
                  m_put_transaction(std::move(i_source.m_put_transaction))
            {
            }

            /** Move assigns a put_transaction, transferring the state from the source.
                @param i_source source to move from. It becomes empty after the call.

            \snippet conc_queue_examples.cpp conc_heter_queue put_transaction move_assign example 1
            \snippet conc_queue_examples.cpp conc_heter_queue put_transaction move_assign example 2 */
            template <
              typename OTHERTYPE,
              typename = typename std::enable_if<
                std::is_same<OTHERTYPE, ELEMENT_COMPLETE_TYPE>::value ||
                std::is_void<ELEMENT_COMPLETE_TYPE>::value>::type>
            put_transaction & operator=(put_transaction<OTHERTYPE> && i_source) noexcept
            {
                if (
                  this !=
                  static_cast<void *>(
                    &i_source)) // cast to void to allow comparing pointers to unrelated types
                {
                    if (!empty())
                        cancel();

                    put_transaction source(std::move(i_source));

                    using namespace density;
                    swap(m_put_transaction, source.m_put_transaction);
                    swap(m_lock, source.m_lock);
                }
                return *this;
            }

            /** Swaps two instances of put_transaction.

                \snippet conc_queue_examples.cpp conc_heter_queue put_transaction swap example 1 */
            friend void swap(put_transaction & i_first, put_transaction & i_second) noexcept
            {
                using namespace std;
                swap(i_first.m_put_transaction, i_second.m_put_transaction);
                swap(i_first.m_lock, i_second.m_lock);
            }

            /** Allocates a memory block associated to the element being added in the queue. The block may be allocated contiguously with
                the elements in the memory pages. If the block does not fit in one page, the block is allocated using non-paged memory services
                of the allocator.

                \n The block doesn't need to be deallocated, and is guaranteed to be valid until the associated element is destroyed. The initial
                    content of the block is undefined.

                @param i_size size in bytes of the block to allocate.
                @param i_alignment alignment of the block to allocate. It must be a non-zero power of 2, and less than or
                        equal to i_size.

                \pre The behavior is undefined if either:
                    - this transaction is empty
                    - the alignment is not valid
                    - the size is not a multiple of the alignment

                <b>Complexity</b>: Unspecified.
                \n <b>Effects on iterators</b>: no iterator is invalidated
                \n <b>Throws</b>: unspecified.
                \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            \snippet conc_queue_examples.cpp conc_heter_queue put_transaction raw_allocate example 1*/
            void * raw_allocate(size_t i_size, size_t i_alignment)
            {
                return m_put_transaction.raw_allocate(i_size, i_alignment);
            }

            /** Allocates a memory block associated to the element being added in the queue, and copies the content from a range
                of iterators. The block may be allocated contiguously with the elements in the memory pages. If the block does not
                fit in one page, the block is allocated using non-paged memory services of the allocator.

                \n The block doesn't need to be deallocated, and is guaranteed to be valid until the associated element is destroyed. The initial
                    content of the block is undefined.

                @param i_begin first element to be copied
                @param i_end first element not to be copied

                \n <b>Requires</b>:
                    - INPUT_ITERATOR must satisfy the requirements of <a href="https://en.cppreference.com/w/cpp/named_req/InputIterator">InputIterator</a>
                    - the value type must be trivially destructible

                \pre The behavior is undefined if either:
                    - this transaction is empty
                    - i_end is not reachable from i_begin

                <b>Complexity</b>: Unspecified.
                \n <b>Effects on iterators</b>: no iterator is invalidated
                \n <b>Throws</b>: unspecified.
                \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects)

            \snippet conc_queue_examples.cpp conc_heter_queue put_transaction raw_allocate_copy example 1*/
            template <typename INPUT_ITERATOR>
            typename std::iterator_traits<INPUT_ITERATOR>::value_type *
              raw_allocate_copy(INPUT_ITERATOR i_begin, INPUT_ITERATOR i_end)
            {
                return m_put_transaction.raw_allocate_copy(i_begin, i_end);
            }

            /** Allocates a memory block associated to the element being added in the queue, and copies the content from a range.
                The block may be allocated contiguously with the elements in the memory pages. If the block does not
                fit in one page, the block is allocated using non-paged memory services of the allocator.

                \n The block doesn't need to be deallocated, and is guaranteed to be valid until the associated element is destroyed. The initial
                    content of the block is undefined.

                @param i_source_range to be copied

                \n <b>Requires</b>:
                    - The iterators of the range must satisfy the requirements of <a href="https://en.cppreference.com/w/cpp/named_req/InputIterator">InputIterator</a>
                    - the value type must be trivially destructible

                \pre The behavior is undefined if either:
                    - this transaction is empty

                <b>Complexity</b>: Unspecified.
                \n <b>Effects on iterators</b>: no iterator is invalidated
                \n <b>Throws</b>: unspecified.
                \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            \snippet conc_queue_examples.cpp conc_heter_queue put_transaction raw_allocate_copy example 2 */
            template <typename INPUT_RANGE>
            auto raw_allocate_copy(const INPUT_RANGE & i_source_range)
              -> decltype(std::declval<put_transaction>().raw_allocate_copy(
                std::begin(i_source_range), std::end(i_source_range)))
            {
                return m_put_transaction.raw_allocate_copy(
                  std::begin(i_source_range), std::end(i_source_range));
            }

            /** Makes the effects of the transaction observable. This object becomes empty.

                \pre The behavior is undefined if either:
                    - this transaction is empty

                <b>Complexity</b>: Constant.
                \n <b>Effects on iterators</b>: no iterator is invalidated
                \n <b>Throws</b>: Nothing. */
            void commit() noexcept
            {
                DENSITY_ASSERT(m_put_transaction && m_lock.owns_lock());
                m_put_transaction.commit();
                m_lock.mutex()->notify_one();
                m_lock.unlock();
            }

            /** Cancel the transaction. This object becomes empty.

                \pre The behavior is undefined if either:
                    - this transaction is empty

                <b>Complexity</b>: Constant.
                \n <b>Effects on iterators</b>: no iterator is invalidated
                \n <b>Throws</b>: Nothing.

            \snippet conc_queue_examples.cpp conc_heter_queue put_transaction cancel example 1 */
            void cancel() noexcept
            {
                DENSITY_ASSERT(m_put_transaction && m_lock.owns_lock());
                m_put_transaction.cancel();
                m_lock.unlock();
            }

            /** Returns true whether this object is not currently bound to a transaction.

            \snippet conc_queue_examples.cpp conc_heter_queue put_transaction empty example 1 */
            bool empty() const noexcept { return m_put_transaction.empty(); }

            /** Returns true whether this object is bound to a transaction. Same to !consume_operation::empty.

            \snippet conc_queue_examples.cpp conc_heter_queue put_transaction operator_bool example 1 */
            explicit operator bool() const noexcept { return m_put_transaction.operator bool(); }


            /** Returns a pointer to the object being added.
                \n <i>Notes</i>:
                - The object is constructed when the transaction is started, so this function always returns a
                    pointer to a valid object.

                \pre The behavior is undefined if either:
                    - this transaction is empty

            \snippet conc_queue_examples.cpp conc_heter_queue put_transaction element_ptr example 1

            \snippet conc_queue_examples.cpp conc_heter_queue put_transaction element_ptr example 2 */
            void * element_ptr() const noexcept
            {
                DENSITY_ASSERT(!empty());
                return m_put_transaction.element_ptr();
            }

            /** Returns a reference to the element being added. This function can be used to modify the element
                    before calling the commit.
                \n <i>Note</i>: An element is observable in the queue only after commit has been called on the
                    put_transaction. The element is constructed at the begin of the transaction, so the
                    returned object is always valid.

                \n <b>Requires</b>:
                    - ELEMENT_COMPLETE_TYPE must not be void

                \pre The behavior is undefined if:
                    - this transaction is empty

            \snippet conc_queue_examples.cpp conc_heter_queue typed_put_transaction element example 1 */
#ifndef DOXYGEN_DOC_GENERATION
            template <
              typename EL                                               = ELEMENT_COMPLETE_TYPE,
              typename std::enable_if<!std::is_void<EL>::value>::type * = nullptr>
            EL &
#else
            ELEMENT_COMPLETE_TYPE &
#endif
              element() const noexcept
            {
                return *static_cast<ELEMENT_COMPLETE_TYPE *>(m_put_transaction.element_ptr());
            }

            /** Returns the type of the object being added.

                \pre The behavior is undefined if either:
                    - this transaction is empty

            \snippet conc_queue_examples.cpp conc_heter_queue put_transaction complete_type example 1 */
            const RUNTIME_TYPE & complete_type() const noexcept
            {
                return m_put_transaction.complete_type();
            }

            /** If this transaction is empty the destructor has no side effects. Otherwise it cancels it.

                \snippet conc_queue_examples.cpp conc_heter_queue put_transaction destroy example 1 */
            ~put_transaction()
            {
                if (m_lock.owns_lock())
                {
                    m_put_transaction.cancel();
                }
            }

            /** \internal - private function, usable only within the library */
            put_transaction(
              PrivateType,
              std::unique_lock<detail::WaitableMutex> && i_lock,
              typename InnerQueue::template put_transaction<ELEMENT_COMPLETE_TYPE> &&
                i_put_transaction) noexcept
                : m_lock(std::move(i_lock)), m_put_transaction(std::move(i_put_transaction))
            {
                if (!m_put_transaction)
                    m_lock.unlock();
            }

          private: // data members
            std::unique_lock<detail::WaitableMutex>                              m_lock;
            typename InnerQueue::template put_transaction<ELEMENT_COMPLETE_TYPE> m_put_transaction;
            template <typename OTHERTYPE> friend class put_transaction;
        };

        /** Move-only class that can be bound to a consume operation, otherwise it's empty.


        Consume functions on conc_heter_queue return a non-empty consume_operation that can be
            used to inspect or alter the element while it is not observable in the queue, and
            commit or cancel the consume.

            A consume_operation is empty when:
                - it is default constructed
                - it is used as source for a move construction or move assignment
                - after a cancel or a commit

            Calling \ref consume_operation::commit "commit", \ref consume_operation::commit_nodestroy "commit_nodestroy",
            \ref consume_operation::cancel "cancel", \ref consume_operation::element_ptr "element_ptr",
            \ref consume_operation::unaligned_element_ptr "unaligned_element_ptr",
            \ref consume_operation::element "element" or \ref consume_operation::complete_type "complete_type" on
            an empty consume_operation triggers undefined behavior. */
        class consume_operation
        {
          public:
            /** Constructs an empty consume_operation

            \snippet conc_queue_examples.cpp conc_heter_queue consume_operation default_construct example 1 */
            consume_operation() noexcept = default;

            /** Copy construction is not allowed

            \snippet conc_queue_examples.cpp conc_heter_queue consume_operation copy_construct example 1 */
            consume_operation(const consume_operation &) = delete;

            /** Copy assignment is not allowed

            \snippet conc_queue_examples.cpp conc_heter_queue consume_operation copy_assign example 1 */
            consume_operation & operator=(const consume_operation &) = delete;

            /** Move constructor. The source is left empty.

            \snippet conc_queue_examples.cpp conc_heter_queue consume_operation move_construct example 1 */
            consume_operation(consume_operation && i_source) noexcept = default;

            /** Move assignment. If this object is not empty, the operation is canceled like in the destructor.
                The source is left empty.

            \snippet conc_queue_examples.cpp conc_heter_queue consume_operation move_assign example 1 */
            consume_operation & operator=(consume_operation && i_source) noexcept
            {
                if (this != &i_source)
                {
                    if (!empty())
                        cancel(); // this unlocks the mutex

                    m_consume_operation = std::move(i_source.m_consume_operation);
                    m_lock              = std::move(i_source.m_lock);
                }
                return *this;
            }

            /** Destructor: cancel the operation (if any).

            \snippet conc_queue_examples.cpp conc_heter_queue consume_operation destroy example 1 */
            ~consume_operation()
            {
                if (m_lock.owns_lock())
                    cancel();
            }

            /** Swaps two instances of consume_operation.

                \snippet conc_queue_examples.cpp conc_heter_queue consume_operation swap example 1 */
            friend void swap(consume_operation & i_first, consume_operation & i_second) noexcept
            {
                std::swap(i_first.m_lock, i_second.m_lock);
                std::swap(i_first.m_consume_operation, i_second.m_consume_operation);
            }

            /** Returns true whether this object does not hold the state of an operation.

            \snippet conc_queue_examples.cpp conc_heter_queue consume_operation empty example 1 */
            bool empty() const noexcept { return m_consume_operation.empty(); }

            /** Returns true whether this object does not hold the state of an operation. Same to !consume_operation::empty.

            \snippet conc_queue_examples.cpp conc_heter_queue consume_operation operator_bool example 1 */
            explicit operator bool() const noexcept { return m_consume_operation.operator bool(); }

            /** Destroys the element, making the consume irreversible. This comnsume_operation becomes empty.

                \pre The behavior is undefined if either:
                    - this object is empty

                <b>Complexity</b>: Constant.
                \n <b>Effects on iterators</b>: no iterator is invalidated
                \n <b>Throws</b>: Nothing. */
            void commit() noexcept
            {
                DENSITY_ASSERT(!empty());
                m_consume_operation.commit();
                m_lock.unlock();
            }

            /** Destroys the element, making the consume irreversible. This comnsume_operation becomes empty.
                The caller should destroy the element before calling this function.
                This object becomes empty.

                \pre The behavior is undefined if either:
                    - this object is empty

                <b>Complexity</b>: Constant.
                \n <b>Effects on iterators</b>: no iterator is invalidated
                \n <b>Throws</b>: Nothing.

            Note: this function may be used to combine a feature of the runtime type on the element with the
                destruction of the element. For example a function queue may improve the performances using a feature
                like invoke_destroy to do both the function call and the destruction of the capture in a single call,
                making a single pseudo v-call instead of two.

            \snippet conc_queue_examples.cpp conc_heter_queue consume_operation commit_nodestroy example 1 */
            void commit_nodestroy() noexcept
            {
                DENSITY_ASSERT(!empty());
                m_consume_operation.commit_nodestroy();
                m_lock.unlock();
            }

            /** Cancel the operation. This consume_operation becomes empty.

                \pre The behavior is undefined if either:
                    - this object is empty

                <b>Complexity</b>: Constant.
                \n <b>Effects on iterators</b>: no iterator is invalidated
                \n <b>Throws</b>: Nothing.

            \snippet conc_queue_examples.cpp conc_heter_queue consume_operation cancel example 1 */
            void cancel() noexcept
            {
                DENSITY_ASSERT(!empty());
                m_consume_operation.cancel();
                m_lock.mutex()->notify_one(); // the element is available again
                m_lock.unlock();
            }

            /** Returns the type of the element being consumed.

                \pre The behavior is undefined if this consume_operation is empty.

                \snippet conc_queue_examples.cpp conc_heter_queue consume_operation complete_type example 1 */
            const RUNTIME_TYPE & complete_type() const noexcept
            {
                return m_consume_operation.complete_type();
            }

            /** Returns a pointer that, if properly aligned to the alignment of the element type, points to the element.
                The returned address is guaranteed to be aligned to min_alignment

                \pre The behavior is undefined if this consume_operation is empty, that is it has been used as source for a move operation.
                \post The returned address is aligned at least on conc_heter_queue::min_alignment.

                \snippet conc_queue_examples.cpp conc_heter_queue consume_operation unaligned_element_ptr example 1 */
            void * unaligned_element_ptr() const noexcept
            {
                return m_consume_operation.unaligned_element_ptr();
            }

            /** Returns a pointer to the element being consumed.

                This call is equivalent to: <code>address_upper_align(unaligned_element_ptr(), complete_type().alignment());</code>

                \pre The behavior is undefined if this consume_operation is empty, that is it has been committed or used as source for a move operation.

                \snippet conc_queue_examples.cpp conc_heter_queue consume_operation element_ptr example 1 */
            void * element_ptr() const noexcept { return m_consume_operation.element_ptr(); }

            /** Returns a reference to the element being consumed.

                \pre The behavior is undefined if this consume_operation is empty, that is it has been committed or used as source for a move operation.
                \pre The behavior is undefined if COMPLETE_ELEMENT_TYPE is not exactly the complete type of the element.

                \snippet conc_queue_examples.cpp conc_heter_queue consume_operation element example 1 */
            template <typename COMPLETE_ELEMENT_TYPE>
            COMPLETE_ELEMENT_TYPE & element() const noexcept
            {
                return m_consume_operation.template element<COMPLETE_ELEMENT_TYPE>();
            }

            /** \internal - private function, usable only within the library */
            consume_operation(
              PrivateType,
              std::unique_lock<detail::WaitableMutex> && i_lock,
              typename InnerQueue::consume_operation &&  i_consume_operation) noexcept
                : m_lock(std::move(i_lock)), m_consume_operation(std::move(i_consume_operation))
            {
            }

            /** \internal - private function, usable only within the library */
            bool start_consume_impl(PrivateType, conc_heter_queue * i_queue)
            {
                if (m_lock.owns_lock())
                    cancel();

                m_lock = std::unique_lock<detail::WaitableMutex>(i_queue->m_mutex);

                bool const result = i_queue->m_queue.try_start_consume(m_consume_operation);
                if (!result)
                    m_lock.unlock();
                return result;
            }

          private:
            std::unique_lock<detail::WaitableMutex> m_lock;
            typename InnerQueue::consume_operation  m_consume_operation;
        };

        /** Appends at the end of the queue an element of type <code>ELEMENT_TYPE</code>, copy-constructing or move-constructing
                it from the source.

            @param i_source object to be used as source to construct of new element.
                - If this argument is an l-value, the new element copy-constructed
                - If this argument is an r-value, the new element move-constructed

            \n <b>Requires</b>:
                - <code>ELEMENT_TYPE</code> must be copy constructible (in case of l-value) or move constructible (in case of r-value)

            <b>Complexity</b>: constant.
            \n <b>Effects on iterators</b>: no iterator is invalidated
            \n <b>Throws</b>: unspecified.
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue push example 1 */
        template <typename ELEMENT_TYPE> void push(ELEMENT_TYPE && i_source)
        {
            return emplace<typename std::decay<ELEMENT_TYPE>::type>(
              std::forward<ELEMENT_TYPE>(i_source));
        }

        /** Appends at the end of the queue an element of type <code>ELEMENT_TYPE</code>, in-place-constructing it from
                a perfect forwarded parameter pack.
            \n <i>Note</i>: the template argument ELEMENT_TYPE can't be deduced from the parameters so it must explicitly specified.

            @param i_construction_params construction parameters for the new element.

            \n <b>Requires</b>:
                - <code>ELEMENT_TYPE</code> must be constructible with <code>std::forward<CONSTRUCTION_PARAMS>(i_construction_params)...</code>

            <b>Complexity</b>: constant.
            \n <b>Effects on iterators</b>: no iterator is invalidated
            \n <b>Throws</b>: unspecified.
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue emplace example 1 */
        template <typename ELEMENT_TYPE, typename... CONSTRUCTION_PARAMS>
        void emplace(CONSTRUCTION_PARAMS &&... i_construction_params)
        {
            start_emplace<ELEMENT_TYPE>(std::forward<CONSTRUCTION_PARAMS>(i_construction_params)...)
              .commit();
        }

        /** Adds at the end of the queue an element of a type known at runtime, default-constructing it.

            @param i_type type of the new element.

            \n <b>Requires</b>:
                - The function <code>RUNTIME_TYPE::default_construct</code> must be invokable. If
                  <code>RUNTIMETYPE</code> is runtime_type this means that <code>default_construct</code> must be
                  included in the feature list.

            <b>Complexity</b>: constant.
            \n <b>Effects on iterators</b>: no iterator is invalidated
            \n <b>Throws</b>: unspecified.
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue dyn_push example 1 */
        void dyn_push(const runtime_type & i_type) { start_dyn_push(i_type).commit(); }

        /** Appends at the end of the queue an element of a type known at runtime, copy-constructing it from the source.

            @param i_type type of the new element.
            @param i_source pointer to the object to use as source. If this pointer does dot point to an object whose
                dynamic type is the target type i_type was bound to, the behavior is undefined.

            \n <b>Requires</b>:
                - The function <code>RUNTIME_TYPE::copy_construct</code> must be invokable. If
                  <code>RUNTIMETYPE</code> is runtime_type this means that <code>copy_construct</code> must be
                  included in the feature list.

            <b>Complexity</b>: constant.
            \n <b>Effects on iterators</b>: no iterator is invalidated
            \n <b>Throws</b>: unspecified.
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue dyn_push_copy example 1 */
        void dyn_push_copy(const runtime_type & i_type, const void * i_source)
        {
            start_dyn_push_copy(i_type, i_source).commit();
        }

        /** Adds at the end of the queue an element of a type known at runtime, move-constructing it from the source.

            @param i_type type of the new element
            @param i_source pointer to the object to use as source. If this pointer does dot point to an object whose
                dynamic type is the target type i_type was bound to, the behavior is undefined.

            \n <b>Requires</b>:
                - The function <code>RUNTIME_TYPE::move_construct</code> must be invokable. If
                  <code>RUNTIMETYPE</code> is runtime_type this means that <code>move_construct</code> must be
                  included in the feature list.

            <b>Complexity</b>: constant.
            \n <b>Effects on iterators</b>: no iterator is invalidated
            \n <b>Throws</b>: unspecified.
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue dyn_push_move example 1 */
        void dyn_push_move(const runtime_type & i_type, void * i_source)
        {
            start_dyn_push_move(i_type, i_source).commit();
        }

        /** Begins a transaction that appends an element of type <code>ELEMENT_TYPE</code>, copy-constructing
                or move-constructing it from the source.
            \n This function allocates the required space, constructs the new element, and returns a transaction object that may be used to
            allocate raw space associated to the element being inserted, or to alter the element in some way.
            \n Call the member function commit on the returned transaction in order to make the effects observable.
            If the transaction is destroyed before commit has been called, the transaction is canceled and it has no observable effects.
            Until the returned transaction is committed or canceled, the queue is not in a consistent state. If any
            function is called in this timespan by the same thread, the behavior is undefined.

            @param i_source object to be used as source to construct of new element.
                - If this argument is an l-value, the new element copy-constructed.
                - If this argument is an r-value, the new element move-constructed.
            @return The associated transaction object.

            \n <b>Requires</b>:
                - <code>ELEMENT_TYPE</code> must be copy constructible (in case of l-value) or move constructible (in case of r-value)
            <b>Complexity</b>: constant.
            \n <b>Effects on iterators</b>: no iterator is invalidated
            \n <b>Throws</b>: unspecified.
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue start_push example 1 */
        template <typename ELEMENT_TYPE>
        put_transaction<typename std::decay<ELEMENT_TYPE>::type>
          start_push(ELEMENT_TYPE && i_source)
        {
            return start_emplace<typename std::decay<ELEMENT_TYPE>::type>(
              std::forward<ELEMENT_TYPE>(i_source));
        }

        /** Begins a transaction that appends an element of a type <code>ELEMENT_TYPE</code>,
            in-place-constructing it from a perfect forwarded parameter pack.
            \n This function allocates the required space, constructs the new element, and returns a transaction object that may be used to
            allocate raw space associated to the element being inserted, or to alter the element in some way.
            \n Call the member function commit on the returned transaction in order to make the effects observable.
            If the transaction is destroyed before commit has been called, the transaction is canceled and it has no observable effects.
            Until the returned transaction is committed or canceled, the queue is not in a consistent state. If any
            function is called in this timespan by the same thread, the behavior is undefined.

            @param i_construction_params construction parameters for the new element.
            @return The associated transaction object.

            \n <b>Requires</b>:
                - <code>ELEMENT_TYPE</code> must be constructible with <code>std::forward<CONSTRUCTION_PARAMS>(i_construction_params)...</code>

            <b>Complexity</b>: constant.
            \n <b>Effects on iterators</b>: no iterator is invalidated
            \n <b>Throws</b>: unspecified.
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue start_emplace example 1 */
        template <typename ELEMENT_TYPE, typename... CONSTRUCTION_PARAMS>
        put_transaction<ELEMENT_TYPE> start_emplace(CONSTRUCTION_PARAMS &&... i_construction_params)
        {
            std::unique_lock<detail::WaitableMutex> lock(m_mutex);
            return put_transaction<ELEMENT_TYPE>(
              PrivateType(),
              std::move(lock),
              m_queue.template start_emplace<ELEMENT_TYPE>(
                std::forward<CONSTRUCTION_PARAMS>(i_construction_params)...));
        }

        /** Begins a transaction that appends an element of a type known at runtime, default-constructing it.
            \n This function allocates space for and constructs the new element, and returns a transaction object that may be used to
            allocate raw space associated to the element being inserted, or to alter the element in some way.
            \n Call the member function commit on the returned transaction in order to make the effects observable.
            If the transaction is destroyed before commit has been called, the transaction is canceled and it has no observable effects.
            Until the returned transaction is committed or canceled, the queue is not in a consistent state. If any
            function is called in this timespan by the same thread, the behavior is undefined.

            @param i_type type of the new element.
            @return The associated transaction object.

            <b>Complexity</b>: constant.
            \n <b>Effects on iterators</b>: no iterator is invalidated
            \n <b>Throws</b>: unspecified.
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue start_dyn_push example 1 */
        put_transaction<> start_dyn_push(const runtime_type & i_type)
        {
            std::unique_lock<detail::WaitableMutex> lock(m_mutex);
            return put_transaction<>(
              PrivateType(), std::move(lock), m_queue.start_dyn_push(i_type));
        }


        /** Begins a transaction that appends an element of a type known at runtime, copy-constructing it from the source..
            \n This function allocates space for and constructs the new element, and returns a transaction object that may be used to
            allocate raw space associated to the element being inserted, or to alter the element in some way.
            \n Call the member function commit on the returned transaction in order to make the effects observable.
            If the transaction is destroyed before commit has been called, the transaction is canceled and it has no observable effects.
            Until the returned transaction is committed or canceled, the queue is not in a consistent state. If any
            function is called in this timespan by the same thread, the behavior is undefined.

            @param i_type type of the new element.
            @param i_source pointer to the object to use as source. If this pointer does dot point to an object whose
                dynamic type is the target type i_type was bound to, the behavior is undefined.
            @return The associated transaction object.

            <b>Complexity</b>: constant.
            \n <b>Effects on iterators</b>: no iterator is invalidated
            \n <b>Throws</b>: unspecified.
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue start_dyn_push_copy example 1 */
        put_transaction<> start_dyn_push_copy(const runtime_type & i_type, const void * i_source)
        {
            std::unique_lock<detail::WaitableMutex> lock(m_mutex);
            return put_transaction<>(
              PrivateType(), std::move(lock), m_queue.start_dyn_push_copy(i_type, i_source));
        }

        /** Begins a transaction that appends an element of a type known at runtime, move-constructing it from the source..
            \n This function allocates space for and constructs the new element, and returns a transaction object that may be used to
            allocate raw space associated to the element being inserted, or to alter the element in some way.
            \n Call the member function commit on the returned transaction in order to make the effects observable.
            If the transaction is destroyed before commit has been called, the transaction is canceled and it has no observable effects.
            Until the returned transaction is committed or canceled, the queue is not in a consistent state. If any
            function is called in this timespan by the same thread, the behavior is undefined.

            @param i_type type of the new element.
            @param i_source pointer to the object to use as source. If this pointer does dot point to an object whose
                dynamic type is the target type i_type was bound to, the behavior is undefined.
            @return The associated transaction object.

            <b>Complexity</b>: constant.
            \n <b>Effects on iterators</b>: no iterator is invalidated
            \n <b>Throws</b>: unspecified.
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue start_dyn_push_move example 1 */
        put_transaction<> start_dyn_push_move(const runtime_type & i_type, void * i_source)
        {
            std::unique_lock<detail::WaitableMutex> lock(m_mutex);
            return put_transaction<>(
              PrivateType(), std::move(lock), m_queue.start_dyn_push_move(i_type, i_source));
        }


        /** Removes and destroy the first element of the queue. This function discards the element. Use a consume function
            if you want to access the element before it gets destroyed.

            This function is equivalent to:

            <code>try_start_consume().commit(); </code>

            \pre The behavior is undefined if the queue is empty.

            <b>Complexity</b>: constant
            \n <b>Effects on iterators</b>: any iterator pointing to the first element is invalidated
            \n <b>Throws</b>: nothing

            \snippet conc_queue_examples.cpp conc_heter_queue pop example 1 */
        void pop() noexcept { try_start_consume().commit(); }

        /** Removes and destroy the first element of the queue, if the queue is not empty. Otherwise it has no effect.
            This function discards the element. Use a consume function if you want to access the element before it
            gets destroyed.

            @return whether an element was actually removed.

            <b>Complexity</b>: constant.
            \n <b>Effects on iterators</b>: any iterator pointing to the first element is invalidated
            \n <b>Throws</b>: nothing
        \snippet conc_queue_examples.cpp conc_heter_queue try_pop example 1 */
        bool try_pop() noexcept
        {
            if (auto operation = try_start_consume())
            {
                operation.commit();
                return true;
            }
            return false;
        }

        /** Tries to start a consume operation.
            @return a consume_operation which is empty if there are no elements to consume

            A non-empty consume must be committed for the consume to have effect.

            \snippet conc_queue_examples.cpp conc_heter_queue try_start_consume example 1 */
        consume_operation try_start_consume() noexcept
        {
            std::unique_lock<detail::WaitableMutex> lock(m_mutex);
            auto                         consume = m_queue.try_start_consume();
            if (!consume)
                lock.unlock();
            return consume_operation(PrivateType(), std::move(lock), std::move(consume));
        }

        /** Tries to start a consume operation using an existing consume_operation object.
            @param i_consume reference to a consume_operation to be used. If it is non-empty
                it gets canceled before trying to start the new consume.
            @return whether i_consume is non-empty after the call, that is whether the queue was
                not empty.

            A non-empty consume must be committed for the consume to have effect.

            This overload is similar to the one taking no arguments and returning a consume_operation.
            For an conc_heter_queue there is no performance difference between the two overloads. Anyway
            for lock-free concurrent queue this overload may be faster.

            \snippet conc_queue_examples.cpp conc_heter_queue try_start_consume_ example 1 */
        bool try_start_consume(consume_operation & i_consume) noexcept
        {
            return i_consume.start_consume_impl(PrivateType(), this);
        }

        /** Starts a consume operation, waiting until there is an element to consume.
            @return a consume_operation which is empty only if the queue is empty and \ref close has been called

            The consume must be committed for it to have effect.
            The mutex is unlocked during the wait, but like for any non-reentrant operation it is locked until the returned
            consume is committed or canceled.

            \pre The behavior is undefined if this thread has a pending non-reentrant operation on this queue.

            \n <b>Throws</b>: nothing

            \snippet conc_queue_examples.cpp conc_heter_queue start_consume example 1 */
        consume_operation start_consume() noexcept
        {
            std::unique_lock<detail::WaitableMutex> lock(m_mutex);
            typename InnerQueue::consume_operation consume;
            m_mutex.wait([&] { return m_queue.try_start_consume(consume) || m_closed; });
            if (consume.empty())
                lock.unlock();
            return consume_operation(PrivateType(), std::move(lock), std::move(consume));
        }

        /** Tries to start a consume operation, waiting at most for the specified duration if the queue is empty.
            @param i_timeout maximum duration of the wait. If it is zero or negative this function does not wait.
            @return a consume_operation which is empty if no element was available before the timeout, or before the queue
                was closed

            See start_consume for the preconditions.

            \n <b>Throws</b>: nothing

            \snippet conc_queue_examples.cpp conc_heter_queue try_start_consume_for example 1 */
        template <typename REP, typename PERIOD>
        consume_operation
          try_start_consume_for(const std::chrono::duration<REP, PERIOD> & i_timeout) noexcept
        {
            std::unique_lock<detail::WaitableMutex> lock(m_mutex);
            typename InnerQueue::consume_operation consume;
            m_mutex.wait_for(
              i_timeout, [&] { return m_queue.try_start_consume(consume) || m_closed; });
            if (consume.empty())
                lock.unlock();
            return consume_operation(PrivateType(), std::move(lock), std::move(consume));
        }

        /** Tries to start a consume operation, waiting at most until the specified time if the queue is empty.
            @param i_deadline time after which this function stops waiting. If it is in the past this function does not wait.
            @return a consume_operation which is empty if no element was available before i_deadline, or before the queue
                was closed

            See start_consume for the preconditions.

            \n <b>Throws</b>: nothing

            \snippet conc_queue_examples.cpp conc_heter_queue try_start_consume_until example 1 */
        template <typename CLOCK, typename DURATION>
        consume_operation try_start_consume_until(
          const std::chrono::time_point<CLOCK, DURATION> & i_deadline) noexcept
        {
            std::unique_lock<detail::WaitableMutex> lock(m_mutex);
            typename InnerQueue::consume_operation consume;
            m_mutex.wait_until(
              i_deadline, [&] { return m_queue.try_start_consume(consume) || m_closed; });
            if (consume.empty())
                lock.unlock();
            return consume_operation(PrivateType(), std::move(lock), std::move(consume));
        }


        /** Move-only class template that can be bound to a reentrant put transaction, otherwise it's empty.

            @tparam ELEMENT_COMPLETE_TYPE Complete type of elements that can be handled by a transaction, or void.
                ELEMENT_COMPLETE_TYPE must decay to itself (it can't be cv-qualified).

            Reentrant transactional put functions on conc_heter_queue return a non-empty reentrant_put_transaction that can be
            used to allocate raw memory in the queue, inspect or alter the element while it is still not observable
            in the queue, and commit or cancel the push.

            A reentrant_put_transaction is empty when:
                - it is default constructed
                - it is used as source for a move construction or move assignment
                - after a cancel or a commit

            Calling \ref reentrant_put_transaction::raw_allocate "raw_allocate", \ref reentrant_put_transaction::raw_allocate_copy "raw_allocate_copy",
            \ref reentrant_put_transaction::commit "commit", \ref reentrant_put_transaction::cancel "cancel", \ref reentrant_put_transaction::element_ptr "element_ptr",
            \ref reentrant_put_transaction::element "element" or \ref reentrant_put_transaction::complete_type "complete_type" on an empty reentrant_put_transaction
            triggers undefined behavior.

            A void reentrant_put_transaction can be move constructed/assigned from any reentrant_put_transaction. A typed reentrant_put_transaction
            can be move constructed/assigned only from a reentrant_put_transaction with the same ELEMENT_COMPLETE_TYPE. */
        template <typename ELEMENT_COMPLETE_TYPE = void> class reentrant_put_transaction
        {
            static_assert(
              std::is_same<
                ELEMENT_COMPLETE_TYPE,
                typename std::decay<ELEMENT_COMPLETE_TYPE>::type>::value,
              "");

          public:
            /** Constructs an empty put transaction */
            reentrant_put_transaction() noexcept = default;

            /** Copy construction is not allowed.

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_put_transaction copy_construct example 1 */
            reentrant_put_transaction(const reentrant_put_transaction &) = delete;

            /** Copy assignment is not allowed.

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_put_transaction copy_assign example 1 */
            reentrant_put_transaction & operator=(const reentrant_put_transaction &) = delete;

            /** Move constructs a reentrant_put_transaction, transferring the state from the source.
                    @param i_source source to move from. It becomes empty after the call.


            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_put_transaction move_construct example 1

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_put_transaction move_construct example 2 */
            template <
              typename OTHERTYPE,
              typename = typename std::enable_if<
                std::is_same<OTHERTYPE, ELEMENT_COMPLETE_TYPE>::value ||
                std::is_void<ELEMENT_COMPLETE_TYPE>::value>::type>
            reentrant_put_transaction(reentrant_put_transaction<OTHERTYPE> && i_source) noexcept
                : m_queue(i_source.m_queue),
                  m_put_transaction(std::move(i_source.m_put_transaction))
            {
                i_source.m_queue = nullptr;
            }

            /** Move assigns a reentrant_put_transaction, transferring the state from the source.
                @param i_source source to move from. It becomes empty after the call.

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_put_transaction move_assign example 1
            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_put_transaction move_assign example 2 */
            template <
              typename OTHERTYPE,
              typename = typename std::enable_if<
                std::is_same<OTHERTYPE, ELEMENT_COMPLETE_TYPE>::value ||
                std::is_void<ELEMENT_COMPLETE_TYPE>::value>::type>
            reentrant_put_transaction &
              operator=(reentrant_put_transaction<OTHERTYPE> && i_source) noexcept
            {
                if (
                  this !=
                  static_cast<void *>(
                    &i_source)) // cast to void to allow comparing pointers to unrelated types
                {
                    if (!empty())
                        cancel(); // this locks the mutex

                    m_put_transaction = std::move(i_source.m_put_transaction);
                    m_queue           = i_source.m_queue;
                    i_source.m_queue  = nullptr;
                }
                return *this;
            }

            /** Swaps two instances of reentrant_put_transaction.

                \snippet conc_queue_examples.cpp conc_heter_queue reentrant_put_transaction swap example 1 */
            friend void swap(
              reentrant_put_transaction & i_first, reentrant_put_transaction & i_second) noexcept
            {
                std::swap(i_first.m_queue, i_second.m_queue);
                std::swap(i_first.m_put_transaction, i_second.m_put_transaction);
            }

            /** Allocates a memory block associated to the element being added in the queue. The block may be allocated contiguously with
                the elements in the memory pages. If the block does not fit in one page, the block is allocated using non-paged memory services
                of the allocator.

                \n The block doesn't need to be deallocated, and is guaranteed to be valid until the associated element is destroyed. The initial
                    content of the block is undefined.

                @param i_size size in bytes of the block to allocate.
                @param i_alignment alignment of the block to allocate. It must be a non-zero power of 2, and less than or
                        equal to i_size.

                \pre The behavior is undefined if either:
                    - this transaction is empty
                    - the alignment is not valid
                    - the size is not a multiple of the alignment

                <b>Complexity</b>: Unspecified.
                \n <b>Effects on iterators</b>: no iterator is invalidated
                \n <b>Throws</b>: unspecified.
                \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_put_transaction raw_allocate example 1*/
            void * raw_allocate(size_t i_size, size_t i_alignment)
            {
                DENSITY_ASSERT(!empty());
                std::lock_guard<detail::WaitableMutex> lock(m_queue->m_mutex);
                return m_put_transaction.raw_allocate(i_size, i_alignment);
            }

            /** Allocates a memory block associated to the element being added in the queue, and copies the content from a range
                of iterators. The block may be allocated contiguously with the elements in the memory pages. If the block does not
                fit in one page, the block is allocated using non-paged memory services of the allocator.

                \n The block doesn't need to be deallocated, and is guaranteed to be valid until the associated element is destroyed. The initial
                    content of the block is undefined.

                @param i_begin first element to be copied
                @param i_end first element not to be copied

                \n <b>Requires</b>:
                    - INPUT_ITERATOR must satisfy the requirements of <a href="https://en.cppreference.com/w/cpp/named_req/InputIterator">InputIterator</a>
                    - the value type must be trivially destructible

                \pre The behavior is undefined if either:
                    - this transaction is empty
                    - i_end is not reachable from i_begin

                <b>Complexity</b>: Unspecified.
                \n <b>Effects on iterators</b>: no iterator is invalidated
                \n <b>Throws</b>: unspecified.
                \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects)

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_put_transaction raw_allocate_copy example 1*/
            template <typename INPUT_ITERATOR>
            typename std::iterator_traits<INPUT_ITERATOR>::value_type *
              raw_allocate_copy(INPUT_ITERATOR i_begin, INPUT_ITERATOR i_end)
            {
                DENSITY_ASSERT(!empty());
                std::lock_guard<detail::WaitableMutex> lock(m_queue->m_mutex);
                return m_put_transaction.raw_allocate_copy(i_begin, i_end);
            }

            /** Allocates a memory block associated to the element being added in the queue, and copies the content from a range.
                The block may be allocated contiguously with the elements in the memory pages. If the block does not
                fit in one page, the block is allocated using non-paged memory services of the allocator.

                \n The block doesn't need to be deallocated, and is guaranteed to be valid until the associated element is destroyed. The initial
                    content of the block is undefined.

                @param i_source_range to be copied

                \n <b>Requires</b>:
                    - The iterators of the range must satisfy the requirements of <a href="https://en.cppreference.com/w/cpp/named_req/InputIterator">InputIterator</a>
                    - the value type must be trivially destructible

                \pre The behavior is undefined if either:
                    - this transaction is empty

                <b>Complexity</b>: Unspecified.
                \n <b>Effects on iterators</b>: no iterator is invalidated
                \n <b>Throws</b>: unspecified.
                \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_put_transaction raw_allocate_copy example 2 */
            template <typename INPUT_RANGE>
            auto raw_allocate_copy(const INPUT_RANGE & i_source_range)
              -> decltype(std::declval<reentrant_put_transaction>().raw_allocate_copy(
                std::begin(i_source_range), std::end(i_source_range)))
            {
                DENSITY_ASSERT(!empty());
                std::lock_guard<detail::WaitableMutex> lock(m_queue->m_mutex);
                return m_put_transaction.raw_allocate_copy(
                  std::begin(i_source_range), std::end(i_source_range));
            }

            /** Makes the effects of the transaction observable. This object becomes empty.

                \pre The behavior is undefined if either:
                    - this transaction is empty

                <b>Complexity</b>: Constant.
                \n <b>Effects on iterators</b>: no iterator is invalidated
                \n <b>Throws</b>: Nothing. */
            void commit() noexcept
            {
                DENSITY_ASSERT(!empty());
                std::lock_guard<detail::WaitableMutex> lock(m_queue->m_mutex);
                m_put_transaction.commit();
                m_queue->end_reentrant_operation();
                m_queue->m_mutex.notify_one();
                m_queue = nullptr;
            }


            /** Cancel the transaction. This object becomes empty.

                \pre The behavior is undefined if either:
                    - this transaction is empty

                <b>Complexity</b>: Constant.
                \n <b>Effects on iterators</b>: no iterator is invalidated
                \n <b>Throws</b>: Nothing.

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_put_transaction cancel example 1 */
            void cancel() noexcept
            {
                DENSITY_ASSERT(!empty());
                std::lock_guard<detail::WaitableMutex> lock(m_queue->m_mutex);
                m_put_transaction.cancel();
                m_queue->end_reentrant_operation();
                m_queue = nullptr;
            }

            /** Returns true whether this object does not hold the state of a transaction.

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_put_transaction empty example 1 */
            bool empty() const noexcept { return m_queue == nullptr; }

            /** Returns true whether this object is bound to a transaction. Same to !consume_operation::empty.

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_put_transaction operator_bool example 1 */
            explicit operator bool() const noexcept { return m_queue != nullptr; }

            /** Returns a pointer to the target queue if a transaction is bound, otherwise returns nullptr

                \snippet conc_queue_examples.cpp conc_heter_queue reentrant_put_transaction queue example 1 */
            conc_heter_queue * queue() const noexcept { return m_queue; }

            /** Returns a pointer to the object being added.
                \n <i>Notes</i>:
                - The object is constructed when the transaction is started, so this function always returns a
                    pointer to a valid object.

                \pre The behavior is undefined if either:
                    - this transaction is empty

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_put_transaction element_ptr example 1

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_put_transaction element_ptr example 2 */
            void * element_ptr() const noexcept { return m_put_transaction.element_ptr(); }

            /** Returns a reference to the element being added. This function can be used to modify the element
                    before calling the commit.
                \n <i>Note</i>: An element is observable in the queue only after commit has been called on the
                    reentrant_put_transaction. The element is constructed at the begin of the transaction, so the
                    returned object is always valid.

                \n <b>Requires</b>:
                    - ELEMENT_COMPLETE_TYPE must not be void

                \pre The behavior is undefined if:
                    - this transaction is empty

            \snippet conc_queue_examples.cpp conc_heter_queue typed_put_transaction element example 1 */
#ifndef DOXYGEN_DOC_GENERATION
            template <
              typename EL                                               = ELEMENT_COMPLETE_TYPE,
              typename std::enable_if<!std::is_void<EL>::value>::type * = nullptr>
            EL &
#else
            ELEMENT_COMPLETE_TYPE &
#endif
              element() const noexcept
            {
                return *static_cast<ELEMENT_COMPLETE_TYPE *>(element_ptr());
            }

            /** Returns the type of the object being added.

                \pre The behavior is undefined if either:
                    - this transaction is empty

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_put_transaction complete_type example 1 */
            const RUNTIME_TYPE & complete_type() const noexcept
            {
                return m_put_transaction.complete_type();
            }

            /** If this transaction is empty the destructor has no side effects. Otherwise it cancels it.

                \snippet conc_queue_examples.cpp conc_heter_queue reentrant_put_transaction destroy example 1 */
            ~reentrant_put_transaction()
            {
                if (m_put_transaction)
                {
                    cancel();
                }
            }

            /** \internal - private function, usable only within the library. The mutex must be locked. */
            reentrant_put_transaction(
              PrivateType,
              conc_heter_queue * i_queue,
              typename InnerQueue::template reentrant_put_transaction<ELEMENT_COMPLETE_TYPE> &&
                i_put_transaction) noexcept
                : m_queue(i_queue), m_put_transaction(std::move(i_put_transaction))
            {
                i_queue->m_reentrant_operation_count++;
            }

          private:
            conc_heter_queue * m_queue = nullptr;
            typename InnerQueue::template reentrant_put_transaction<ELEMENT_COMPLETE_TYPE>
              m_put_transaction;
            template <typename OTHERTYPE> friend class reentrant_put_transaction;
        };


        /** Move-only class that can be bound to a reentrant consume operation, otherwise it's empty.

        Reentrant consume functions on conc_heter_queue return a non-empty reentrant_consume_operation that can be
            used to inspect or alter the element while it is not observable in the queue, and
            commit or cancel the consume.

            A reentrant_consume_operation is empty when:
                - it is default constructed
                - it is used as source for a move construction or move assignment
                - after a cancel or a commit

            Calling \ref reentrant_consume_operation::commit "commit", \ref reentrant_consume_operation::commit_nodestroy "commit_nodestroy",
            \ref reentrant_consume_operation::cancel "cancel", \ref reentrant_consume_operation::element_ptr "element_ptr",
            \ref reentrant_consume_operation::unaligned_element_ptr "unaligned_element_ptr",
            \ref reentrant_consume_operation::element "element" or \ref reentrant_consume_operation::complete_type "complete_type" on
            an empty reentrant_consume_operation triggers undefined behavior. */
        class reentrant_consume_operation
        {
          public:
            /** Constructs an empty reentrant_consume_operation

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_consume_operation default_construct example 1 */
            reentrant_consume_operation() noexcept = default;

            /** Copy construction is not allowed

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_consume_operation copy_construct example 1 */
            reentrant_consume_operation(const reentrant_consume_operation &) = delete;

            /** Copy assignment is not allowed

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_consume_operation copy_assign example 1 */
            reentrant_consume_operation & operator=(const reentrant_consume_operation &) = delete;

            /** Move constructor. The source is left empty.

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_consume_operation move_construct example 1 */
            reentrant_consume_operation(reentrant_consume_operation && i_source) noexcept = default;

            /** Move assignment. If this object is not empty, the operation is canceled like in the destructor.
                The source is left empty.

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_consume_operation move_assign example 1 */
            reentrant_consume_operation &
              operator=(reentrant_consume_operation && i_source) noexcept
            {
                if (this != &i_source)
                {
                    if (!empty())
                        cancel(); // this locks the mutex

                    m_consume_operation = std::move(i_source.m_consume_operation);
                    m_queue             = i_source.m_queue;
                }
                return *this;
            }

            /** Destructor: cancel the operation (if any).

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_consume_operation destroy example 1 */
            ~reentrant_consume_operation()
            {
                if (!empty())
                {
                    cancel();
                }
            }

            /** Swaps two instances of reentrant_consume_operation.

                \snippet conc_queue_examples.cpp conc_heter_queue reentrant_consume_operation swap example 1 */
            friend void swap(
              reentrant_consume_operation & i_first,
              reentrant_consume_operation & i_second) noexcept
            {
                std::swap(i_first.m_queue, i_second.m_queue);
                std::swap(i_first.m_consume_operation, i_second.m_consume_operation);
            }

            /** Returns true whether this object does not hold the state of an operation.

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_consume_operation empty example 1 */
            bool empty() const noexcept { return m_consume_operation.empty(); }

            /** Returns true whether this object does not hold the state of an operation. Same to !reentrant_consume_operation::empty.

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_consume_operation operator_bool example 1 */
            explicit operator bool() const noexcept { return m_consume_operation.operator bool(); }

            /** Returns a pointer to the target queue if a transaction is bound, otherwise returns nullptr

                \snippet conc_queue_examples.cpp conc_heter_queue reentrant_consume_operation queue example 1 */
            conc_heter_queue * queue() const noexcept { return empty() ? nullptr : m_queue; }

            /** Destroys the element, making the consume irreversible. This comnsume_operation becomes empty.

                \pre The behavior is undefined if either:
                    - this object is empty

                <b>Complexity</b>: Constant.
                \n <b>Effects on iterators</b>: no iterator is invalidated
                \n <b>Throws</b>: Nothing. */
            void commit() noexcept
            {
                DENSITY_ASSERT(!empty());
                std::lock_guard<detail::WaitableMutex> lock(m_queue->m_mutex);
                m_consume_operation.commit();
                m_queue->end_reentrant_operation();
            }

            /** Destroys the element, making the consume irreversible. This comnsume_operation becomes empty.
                The caller should destroy the element before calling this function.
                This object becomes empty.

                \pre The behavior is undefined if either:
                    - this object is empty

                <b>Complexity</b>: Constant.
                \n <b>Effects on iterators</b>: no iterator is invalidated
                \n <b>Throws</b>: Nothing.

            Note: this function may be used to combine a feature of the runtime type on the element with the
                destruction of the element. For example a function queue may improve the performances using a feature
                like invoke_destroy to do both the function call and the destruction of the capture in a single call,
                making a single pseudo v-call instead of two.

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_consume_operation commit_nodestroy example 1 */
            void commit_nodestroy() noexcept
            {
                DENSITY_ASSERT(!empty());
                std::lock_guard<detail::WaitableMutex> lock(m_queue->m_mutex);
                m_consume_operation.commit_nodestroy();
                m_queue->end_reentrant_operation();
            }

            /** Cancel the operation. This reentrant_consume_operation becomes empty.

                \pre The behavior is undefined if either:
                    - this object is empty

                <b>Complexity</b>: Constant.
                \n <b>Effects on iterators</b>: no iterator is invalidated
                \n <b>Throws</b>: Nothing.

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_consume_operation cancel example 1 */
            void cancel() noexcept
            {
                DENSITY_ASSERT(!empty());
                std::lock_guard<detail::WaitableMutex> lock(m_queue->m_mutex);
                m_consume_operation.cancel();
                m_queue->end_reentrant_operation();
                m_queue->m_mutex.notify_one(); // the element is available again
            }

            /** Returns the type of the element being consumed.

                \pre The behavior is undefined if this reentrant_consume_operation is empty.

                \snippet conc_queue_examples.cpp conc_heter_queue reentrant_consume_operation complete_type example 1 */
            const RUNTIME_TYPE & complete_type() const noexcept
            {
                return m_consume_operation.complete_type();
            }

            /** Returns a pointer that, if properly aligned to the alignment of the element type, points to the element.
                The returned address is guaranteed to be aligned to min_alignment

                \pre The behavior is undefined if this reentrant_consume_operation is empty, that is it has been used as source for a move operation.
                \post The returned address is aligned at least on conc_heter_queue::min_alignment.

                \snippet conc_queue_examples.cpp conc_heter_queue reentrant_consume_operation unaligned_element_ptr example 1 */
            void * unaligned_element_ptr() const noexcept
            {
                return m_consume_operation.unaligned_element_ptr();
            }

            /** Returns a pointer to the element being consumed.

                This call is equivalent to: <code>address_upper_align(unaligned_element_ptr(), complete_type().alignment());</code>

                \pre The behavior is undefined if this reentrant_consume_operation is empty, that is it has been committed or used as source for a move operation.

                \snippet conc_queue_examples.cpp conc_heter_queue reentrant_consume_operation element_ptr example 1 */
            void * element_ptr() const noexcept { return m_consume_operation.element_ptr(); }

            /** Returns a reference to the element being consumed.

                \pre The behavior is undefined if this reentrant_consume_operation is empty, that is it has been committed or used as source for a move operation.
                \pre The behavior is undefined if COMPLETE_ELEMENT_TYPE is not exactly the complete type of the element.

                \snippet conc_queue_examples.cpp conc_heter_queue reentrant_consume_operation element example 1 */
            template <typename COMPLETE_ELEMENT_TYPE>
            COMPLETE_ELEMENT_TYPE & element() const noexcept
            {
                return m_consume_operation.template element<COMPLETE_ELEMENT_TYPE>();
            }

            /** \internal - private function, usable only within the library. The mutex must be locked. */
            reentrant_consume_operation(
              PrivateType,
              conc_heter_queue *                                  i_queue,
              typename InnerQueue::reentrant_consume_operation && i_consume_operation) noexcept
                : m_queue(i_queue), m_consume_operation(std::move(i_consume_operation))
            {
                if (!empty())
                    i_queue->m_reentrant_operation_count++;
            }

            /** \internal - private function, usable only within the library */
            bool start_consume_impl(PrivateType, conc_heter_queue * i_queue)
            {
                DENSITY_ASSUME(i_queue != nullptr);

                /* Never lock two mutexes at the same time, otherwise two threads switching between the same queues
                    in opposite directions may deadlock. */
                if (m_queue != i_queue && !empty())
                    cancel();

                /* If this object is still not empty try_start_reentrant_consume cancels the operation, so the mutex must
                    be locked in any case. No thread has to be notified for the canceled element: this consume can't fail,
                    so the number of available elements does not increase. */
                std::lock_guard<detail::WaitableMutex> lock(i_queue->m_mutex);
                bool const                             was_empty = empty();
                m_queue                                          = i_queue;
                bool const result = m_queue->m_queue.try_start_reentrant_consume(m_consume_operation);
                DENSITY_ASSERT_INTERNAL(was_empty || result);
                if (was_empty && result)
                    m_queue->m_reentrant_operation_count++;
                return result;
            }

          private:
            conc_heter_queue *                               m_queue = nullptr;
            typename InnerQueue::reentrant_consume_operation m_consume_operation;
        };

        /** Same to conc_heter_queue::push, but allows reentrancy: during the construction of the element the queue is in a
            valid state.

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_push example 1 */
        template <typename ELEMENT_TYPE> void reentrant_push(ELEMENT_TYPE && i_source)
        {
            return reentrant_emplace<ELEMENT_TYPE>(std::forward<ELEMENT_TYPE>(i_source));
        }

        /** Same to conc_heter_queue::emplace, but allows reentrancy: during the construction of the element the queue is in a
            valid state.

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_emplace example 1 */
        template <typename ELEMENT_TYPE, typename... CONSTRUCTION_PARAMS>
        void reentrant_emplace(CONSTRUCTION_PARAMS &&... i_construction_params)
        {
            start_reentrant_emplace<typename std::decay<ELEMENT_TYPE>::type>(
              std::forward<CONSTRUCTION_PARAMS>(i_construction_params)...)
              .commit();
        }

        /** Same to conc_heter_queue::dyn_push, but allows reentrancy: during the construction of the element the queue is in a
            valid state.

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_dyn_push example 1 */
        void reentrant_dyn_push(const runtime_type & i_type)
        {
            start_reentrant_dyn_push(i_type).commit();
        }

        /** Same to conc_heter_queue::dyn_push_copy, but allows reentrancy: during the construction of the element the queue is in a
            valid state.

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_dyn_push_copy example 1 */
        void reentrant_dyn_push_copy(const runtime_type & i_type, const void * i_source)
        {
            start_reentrant_dyn_push_copy(i_type, i_source).commit();
        }

        /** Same to conc_heter_queue::dyn_push_move, but allows reentrancy: during the construction of the element the queue is in a
            valid state.

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_dyn_push_move example 1 */
        void reentrant_dyn_push_move(const runtime_type & i_type, void * i_source)
        {
            start_reentrant_dyn_push_move(i_type, i_source).commit();
        }

        /** Same to conc_heter_queue::start_push, but allows reentrancy: during the construction of the element, and until the state of
            the transaction gets destroyed, the queue is in a valid state.

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue start_reentrant_push example 1 */
        template <typename ELEMENT_TYPE>
        reentrant_put_transaction<typename std::decay<ELEMENT_TYPE>::type>
          start_reentrant_push(ELEMENT_TYPE && i_source)
        {
            return start_reentrant_emplace<typename std::decay<ELEMENT_TYPE>::type>(
              std::forward<ELEMENT_TYPE>(i_source));
        }

        /** Same to conc_heter_queue::start_emplace, but allows reentrancy: during the construction of the element, and until the state of
            the transaction gets destroyed, the queue is in a valid state.

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue start_reentrant_emplace example 1 */
        template <typename ELEMENT_TYPE, typename... CONSTRUCTION_PARAMS>
        reentrant_put_transaction<ELEMENT_TYPE>
          start_reentrant_emplace(CONSTRUCTION_PARAMS &&... i_construction_params)
        {
            std::lock_guard<detail::WaitableMutex> lock(m_mutex);
            auto put_transaction = m_queue.template start_reentrant_emplace<ELEMENT_TYPE>(
              std::forward<CONSTRUCTION_PARAMS>(i_construction_params)...);
            return reentrant_put_transaction<ELEMENT_TYPE>(
              PrivateType(), this, std::move(put_transaction));
        }

        /** Same to conc_heter_queue::start_dyn_push, but allows reentrancy: during the construction of the element, and until the state of
            the transaction gets destroyed, the queue is in a valid state.

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue start_reentrant_dyn_push example 1 */
        reentrant_put_transaction<> start_reentrant_dyn_push(const runtime_type & i_type)
        {
            std::lock_guard<detail::WaitableMutex> lock(m_mutex);
            auto                        put_transaction = m_queue.start_reentrant_dyn_push(i_type);
            return reentrant_put_transaction<>(PrivateType(), this, std::move(put_transaction));
        }


        /** Same to conc_heter_queue::start_dyn_push_copy, but allows reentrancy: during the construction of the element, and until the state of
            the transaction gets destroyed, the queue is in a valid state.

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue start_reentrant_dyn_push_copy example 1 */
        reentrant_put_transaction<>
          start_reentrant_dyn_push_copy(const runtime_type & i_type, const void * i_source)
        {
            std::lock_guard<detail::WaitableMutex> lock(m_mutex);
            auto put_transaction = m_queue.start_reentrant_dyn_push_copy(i_type, i_source);
            return reentrant_put_transaction<>(PrivateType(), this, std::move(put_transaction));
        }

        /** Same to conc_heter_queue::start_dyn_push_move, but allows reentrancy: during the construction of the element, and until the state of
            the transaction gets destroyed, the queue is in a valid state.

            <b>Examples</b>
            \snippet conc_queue_examples.cpp conc_heter_queue start_reentrant_dyn_push_move example 1 */
        reentrant_put_transaction<>
          start_reentrant_dyn_push_move(const runtime_type & i_type, void * i_source)
        {
            std::lock_guard<detail::WaitableMutex> lock(m_mutex);
            auto put_transaction = m_queue.start_reentrant_dyn_push_move(i_type, i_source);
            return reentrant_put_transaction<>(PrivateType(), this, std::move(put_transaction));
        }

        /** Removes and destroy the first element of the queue. This is the reentrant version of pop.
            This function discards the element. Use a consume function if you want to access the
            element before it gets destroyed.

            This function is equivalent to:

            <code>try_start_reentrant_consume().commit(); </code>

            \pre The behavior is undefined if the queue is empty.

            <b>Complexity</b>: constant
            \n <b>Effects on iterators</b>: any iterator pointing to the first element is invalidated
            \n <b>Throws</b>: nothing

            \snippet conc_queue_examples.cpp conc_heter_queue reentrant_pop example 1 */
        void reentrant_pop() noexcept { try_start_reentrant_consume().commit(); }

        /** Removes and destroy the first element of the queue, if the queue is not empty. Otherwise it has no effect.
            This is the reentrant version of try_pop.
            This function discards the element. Use a consume function if you want to access the element before it
            gets destroyed.

            @return whether an element was actually removed.

            <b>Complexity</b>: constant.
            \n <b>Effects on iterators</b>: any iterator pointing to the first element is invalidated
            \n <b>Throws</b>: nothing
        \snippet conc_queue_examples.cpp conc_heter_queue try_reentrant_pop example 1 */
        bool try_reentrant_pop() noexcept
        {
            if (auto operation = try_start_reentrant_consume())
            {
                operation.commit();
                return true;
            }
            return false;
        }


        /** Tries to start a reentrant consume operation.
            This is the reentrant version of try_start_consume.

            @return a consume_operation which is empty if there are no elements to consume

            A non-empty consume must be committed for the consume to have effect.

            \snippet conc_queue_examples.cpp conc_heter_queue try_start_reentrant_consume example 1 */
        reentrant_consume_operation try_start_reentrant_consume() noexcept
        {
            std::lock_guard<detail::WaitableMutex> lock(m_mutex);
            return reentrant_consume_operation(
              PrivateType(), this, m_queue.try_start_reentrant_consume());
        }

        /** Tries to start a consume operation using an existing consume_operation object.
            This is the reentrant version of try_start_consume.

            @param i_consume reference to a consume_operation to be used. If it is non-empty
                it gets canceled before trying to start the new consume.
            @return whether i_consume is non-empty after the call, that is whether the queue was
                not empty.

            A non-empty consume must be committed for the consume to have effect.

            This overload is similar to the one taking no arguments and returning a consume_operation.
            For an conc_heter_queue there is no performance difference between the two overloads. Anyway
            for lock-free concurrent queue this overload may be faster.

            \snippet conc_queue_examples.cpp conc_heter_queue try_start_reentrant_consume_ example 1 */
        bool try_start_reentrant_consume(reentrant_consume_operation & i_consume) noexcept
        {
            return i_consume.start_consume_impl(PrivateType(), this);
        }

        /** Starts a reentrant consume operation, waiting until there is an element to consume.
            @return a reentrant_consume_operation which is empty only if the queue is empty and \ref close has been called

            The consume must be committed for it to have effect.
            The mutex is locked only when the operation starts and when it is committed or canceled, so in the meanwhile the
            other threads can use the queue.

            \pre The behavior is undefined if this thread has a pending non-reentrant operation on this queue. If this thread holds the only uncommitted put of the queue, the wait never ends.

            \n <b>Throws</b>: nothing

            \snippet conc_queue_examples.cpp conc_heter_queue start_reentrant_consume example 1 */
        reentrant_consume_operation start_reentrant_consume() noexcept
        {
            std::lock_guard<detail::WaitableMutex> lock(m_mutex);
            typename InnerQueue::reentrant_consume_operation consume;
            m_mutex.wait([&] { return m_queue.try_start_reentrant_consume(consume) || m_closed; });
            return reentrant_consume_operation(PrivateType(), this, std::move(consume));
        }

        /** Tries to start a reentrant consume operation, waiting at most for the specified duration if the queue is empty.
            @param i_timeout maximum duration of the wait. If it is zero or negative this function does not wait.
            @return a reentrant_consume_operation which is empty if no element was available before the timeout, or before
                the queue was closed

            See start_reentrant_consume for the preconditions.

            \n <b>Throws</b>: nothing

            \snippet conc_queue_examples.cpp conc_heter_queue try_start_reentrant_consume_for example 1 */
        template <typename REP, typename PERIOD>
        reentrant_consume_operation
          try_start_reentrant_consume_for(const std::chrono::duration<REP, PERIOD> & i_timeout) noexcept
        {
            std::lock_guard<detail::WaitableMutex> lock(m_mutex);
            typename InnerQueue::reentrant_consume_operation consume;
            m_mutex.wait_for(
              i_timeout, [&] { return m_queue.try_start_reentrant_consume(consume) || m_closed; });
            return reentrant_consume_operation(PrivateType(), this, std::move(consume));
        }

        /** Tries to start a reentrant consume operation, waiting at most until the specified time if the queue is empty.
            @param i_deadline time after which this function stops waiting. If it is in the past this function does not wait.
            @return a reentrant_consume_operation which is empty if no element was available before i_deadline, or before
                the queue was closed

            See start_reentrant_consume for the preconditions.

            \n <b>Throws</b>: nothing

            \snippet conc_queue_examples.cpp conc_heter_queue try_start_reentrant_consume_until example 1 */
        template <typename CLOCK, typename DURATION>
        reentrant_consume_operation try_start_reentrant_consume_until(
          const std::chrono::time_point<CLOCK, DURATION> & i_deadline) noexcept
        {
            std::lock_guard<detail::WaitableMutex> lock(m_mutex);
            typename InnerQueue::reentrant_consume_operation consume;
            m_mutex.wait_until(
              i_deadline, [&] { return m_queue.try_start_reentrant_consume(consume) || m_closed; });
            return reentrant_consume_operation(PrivateType(), this, std::move(consume));
        }

      private:
        /** Must be called with the mutex locked, when a reentrant put or consume is committed or canceled. */
        void end_reentrant_operation() noexcept
        {
            DENSITY_ASSERT_INTERNAL(m_reentrant_operation_count > 0);
            if (--m_reentrant_operation_count == 0)
                m_mutex.notify_waiting_for_all();
        }

        /** Takes all the elements, if possible. The mutex must be locked, and o_elements must be empty.
            @return whether it is useless to wait, because the elements have been taken or the queue is closed and empty */
        bool take_all_impl(InnerQueue & o_elements) noexcept
        {
            if (m_queue.empty())
                return m_closed;

            /* The reentrant operations have a pointer to their element, that would be moved to o_elements. When they end they
                modify the queue that contains it: they know only this queue, and the mutex does not protect o_elements. */
            if (m_reentrant_operation_count != 0)
                return false;

            swap(o_elements, m_queue);
            return true;
        }

      private:
        // in this order the members used by every operation are contiguous
        InnerQueue                    m_queue;
        mutable detail::WaitableMutex m_mutex;

        /** Number of reentrant puts and consumes started, but not committed or canceled yet. Protected by m_mutex. */
        size_t m_reentrant_operation_count = 0;

        /** Whether close has been called. Protected by m_mutex. */
        bool m_closed = false;
    };


} // namespace density
