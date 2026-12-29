
//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2018.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

#pragma once
#include <density/conc_heter_queue.h>
#include <density/detail/function_runtime_type.h>
#include <density/function_queue.h>

namespace density
{
    template <
      typename CALLABLE,
      typename ALLOCATOR_TYPE       = default_allocator,
      function_type_erasure ERASURE = function_standard_erasure>
    class conc_function_queue;

    /** Thread-safe heterogeneous FIFO pseudo-container specialized to hold callable objects. conc_function_queue is an adaptor for conc_heter_queue.

        @tparam CALLABLE Signature required to the callable objects. Must be in the form RET_VAL (PARAMS...)
        @tparam ALLOCATOR_TYPE Allocator type to be used. This type must satisfy the requirements of both \ref UntypedAllocator_requirements
                "UntypedAllocator" and \ref PagedAllocator_requirements "PagedAllocator". The default is density::default_allocator.
        @tparam ERASURE Type erasure to use the callable objects. Must be a member of density::function_type_erasure.

        conc_function_queue is basically a function_queue protected from data-races by a mutex. Non-reentrant operations (put or
        consumes) lock the mutex only once. Reentrant operations lock the mutex once when starting, and a second time to commit or cancel. Anyway
        in the middle of the operation the queue is not locked, and it can be used by the same thread or by other threads.
        \n <code>reentrant_put_transaction::commit</code>, <code>reentrant_put_transaction::cancel</code>, <code>reentrant_consume_operation::commit</code> and
        <code>reentrant_consume_operation::cancel</code> are all noexcept functions that lock a mutex in a controlled context (no reentrancy, no callbacks,
        no possibility of deadlocks). The lock of the mutex should never throw in this context, but if for some reasons it does, the runtime will call std::terminate.

        If ERASURE == function_manual_clear, conc_function_queue is not able to destroy the callable objects without invoking them.
            This produces a performance benefit, but:
            - The function conc_function_queue::clear can't be used (calling it causes undefined behavior)
            - When the destructor of conc_function_queue is called, the queue must be already empty

        \n Implementation note: If ERASURE == function_manual_clear, a runtime type associated with a value is actually a pointer to a function
            that invokes and destroys the callable object. In this case the size of a value is a pair of pointers, plus the capture (if any).
            \n If ERASURE == function_standard_erasure the runtime type has an additional pointer to a function that destroys the callable object
            without invoking it.

        \n <b>Thread safeness</b>: Put and consumes can be executed concurrently.
        \n <b>Exception safeness</b>: Any function of conc_function_queue is noexcept or provides the strong exception guarantee.
    */
#ifndef DOXYGEN_DOC_GENERATION
    template <
      typename RET_VAL,
      typename... PARAMS,
      typename ALLOCATOR_TYPE,
      function_type_erasure ERASURE>
    class conc_function_queue<RET_VAL(PARAMS...), ALLOCATOR_TYPE, ERASURE>
#else
    template <
      typename CALLABLE,
      typename ALLOCATOR_TYPE       = default_allocator,
      function_type_erasure ERASURE = function_standard_erasure>
    class conc_function_queue
#endif
    {
      private:
        using UnderlyingQueue = conc_heter_queue<
          detail::FunctionRuntimeType<ERASURE, RET_VAL(PARAMS...)>,
          ALLOCATOR_TYPE>;
        UnderlyingQueue m_queue;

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

        /** Default constructor.

        \snippet conc_func_queue_examples.cpp conc_function_queue default construct example 1 */
        conc_function_queue() noexcept = default;

        /** Move constructor.

        \snippet conc_func_queue_examples.cpp conc_function_queue move construct example 1 */
        conc_function_queue(conc_function_queue && i_source) noexcept = default;

        /** Move assignment.

        \snippet conc_func_queue_examples.cpp conc_function_queue move assign example 1 */
        conc_function_queue & operator=(conc_function_queue && i_source) noexcept = default;

        /** Swaps two function queues.

        \snippet conc_func_queue_examples.cpp conc_function_queue swap example 1 */
        friend void swap(conc_function_queue & i_first, conc_function_queue & i_second) noexcept
        {
            using std::swap;
            swap(i_first.m_queue, i_second.m_queue);
        }

        /** Destructor */
        ~conc_function_queue()
        {
            auto erasure = ERASURE;
            if (erasure == function_manual_clear)
            {
                DENSITY_ASSERT(empty());
            }
        }

        /** Alias to conc_heter_queue::put_transaction. */
        template <typename ELEMENT_COMPLETE_TYPE>
        using put_transaction =
          typename UnderlyingQueue::template put_transaction<ELEMENT_COMPLETE_TYPE>;

        /** Alias to conc_heter_queue::reentrant_put_transaction. */
        template <typename ELEMENT_COMPLETE_TYPE>
        using reentrant_put_transaction =
          typename UnderlyingQueue::template reentrant_put_transaction<ELEMENT_COMPLETE_TYPE>;

        /** Alias to lf_heter_queue::consume_operation. */
        using consume_operation = typename UnderlyingQueue::consume_operation;

        /** Alias to lf_heter_queue::reentrant_consume_operation. */
        using reentrant_consume_operation = typename UnderlyingQueue::reentrant_consume_operation;

        /** Adds at the end of the queue a callable object.

        See conc_heter_queue::push for a detailed description.

        \snippet conc_func_queue_examples.cpp conc_function_queue push example 1
        \snippet conc_func_queue_examples.cpp conc_function_queue push example 2
        \snippet conc_func_queue_examples.cpp conc_function_queue push example 3 */
        template <typename ELEMENT_COMPLETE_TYPE> void push(ELEMENT_COMPLETE_TYPE && i_source)
        {
            m_queue.push(std::forward<ELEMENT_COMPLETE_TYPE>(i_source));
        }

        /** Adds at the end of the queue a callable object of type <code>ELEMENT_COMPLETE_TYPE</code>, in-place-constructing it from
                a perfect forwarded parameter pack.
            \n <i>Note</i>: the template argument <code>ELEMENT_COMPLETE_TYPE</code> can't be deduced from the parameters so it must explicitly specified.

            See conc_heter_queue::emplace for a detailed description.

        \snippet conc_func_queue_examples.cpp conc_function_queue emplace example 1 */
        template <typename ELEMENT_COMPLETE_TYPE, typename... CONSTRUCTION_PARAMS>
        void emplace(CONSTRUCTION_PARAMS &&... i_construction_params)
        {
            m_queue.template emplace<ELEMENT_COMPLETE_TYPE>(
              std::forward<CONSTRUCTION_PARAMS>(i_construction_params)...);
        }

        /** Begins a transaction that appends an element of type <code>ELEMENT_TYPE</code>, copy-constructing
                or move-constructing it from the source.

            See conc_heter_queue::start_push for a detailed description.

            <b>Examples</b>
            \snippet conc_func_queue_examples.cpp conc_function_queue start_push example 1 */
        template <typename ELEMENT_TYPE>
        put_transaction<typename std::decay<ELEMENT_TYPE>::type>
          start_push(ELEMENT_TYPE && i_source)
        {
            return m_queue.start_push(std::forward<ELEMENT_TYPE>(i_source));
        }


        /** Begins a transaction that appends an element of a type <code>ELEMENT_TYPE</code>,
            in-place-constructing it from a perfect forwarded parameter pack.

            See conc_heter_queue::start_emplace for a detailed description.

            <b>Examples</b>
            \snippet conc_func_queue_examples.cpp conc_function_queue start_emplace example 1 */
        template <typename ELEMENT_TYPE, typename... CONSTRUCTION_PARAMS>
        put_transaction<ELEMENT_TYPE> start_emplace(CONSTRUCTION_PARAMS &&... i_construction_params)
        {
            return m_queue.template start_emplace<ELEMENT_TYPE>(
              std::forward<ELEMENT_TYPE>(i_construction_params)...);
        }

        /** Adds at the end of the queue a callable object.

        See conc_heter_queue::reentrant_push for a detailed description.

        \snippet conc_func_queue_examples.cpp conc_function_queue reentrant_push example 1 */
        template <typename ELEMENT_COMPLETE_TYPE>
        void reentrant_push(ELEMENT_COMPLETE_TYPE && i_source)
        {
            m_queue.reentrant_push(std::forward<ELEMENT_COMPLETE_TYPE>(i_source));
        }

        /** Adds at the end of the queue a callable object of type <code>ELEMENT_COMPLETE_TYPE</code>, in-place-constructing it from
                a perfect forwarded parameter pack.
            \n <i>Note</i>: the template argument <code>ELEMENT_COMPLETE_TYPE</code> can't be deduced from the parameters so it must explicitly specified.

            See conc_heter_queue::reentrant_emplace for a detailed description.

        \snippet conc_func_queue_examples.cpp conc_function_queue reentrant_emplace example 1 */
        template <typename ELEMENT_COMPLETE_TYPE, typename... CONSTRUCTION_PARAMS>
        void reentrant_emplace(CONSTRUCTION_PARAMS &&... i_construction_params)
        {
            m_queue.template reentrant_emplace<ELEMENT_COMPLETE_TYPE>(
              std::forward<CONSTRUCTION_PARAMS>(i_construction_params)...);
        }

        /** Begins a transaction that appends an element of type <code>ELEMENT_TYPE</code>, copy-constructing
                or move-constructing it from the source.

            See conc_heter_queue::start_reentrant_push for a detailed description.

            <b>Examples</b>
            \snippet conc_func_queue_examples.cpp conc_function_queue start_reentrant_push example 1 */
        template <typename ELEMENT_TYPE>
        reentrant_put_transaction<typename std::decay<ELEMENT_TYPE>::type>
          start_reentrant_push(ELEMENT_TYPE && i_source)
        {
            return m_queue.start_reentrant_push(std::forward<ELEMENT_TYPE>(i_source));
        }


        /** Begins a transaction that appends an element of a type <code>ELEMENT_TYPE</code>,
            in-place-constructing it from a perfect forwarded parameter pack.

            See conc_heter_queue::start_reentrant_emplace for a detailed description.

            <b>Examples</b>
            \snippet conc_func_queue_examples.cpp conc_function_queue start_reentrant_emplace example 1 */
        template <typename ELEMENT_TYPE, typename... CONSTRUCTION_PARAMS>
        reentrant_put_transaction<ELEMENT_TYPE>
          start_reentrant_emplace(CONSTRUCTION_PARAMS &&... i_construction_params)
        {
            return m_queue.template start_reentrant_emplace<ELEMENT_TYPE>(
              std::forward<ELEMENT_TYPE>(i_construction_params)...);
        }

        /** If the queue is not empty, invokes the first function object of the queue and then deletes it
            from the queue. Otherwise no operation is performed.

            @param i_params parameters to be forwarded to the function object
            @return If RET_VAL is void, the return value is a boolean indicating whether a callable object was consumed.
                Otherwise the return value is an optional that contains the value returned by the callable object, or
                an empty optional in case the queue was empty.

            This function is not reentrant: if the callable object accesses in any way this queue, the behavior
            is undefined. Use conc_function_queue::try_reentrant_consume if you are not sure about what the callable object may do.

            \b Throws: unspecified
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            \snippet conc_func_queue_examples.cpp conc_function_queue try_consume example 1 */
        typename std::conditional<std::is_void<RET_VAL>::value, bool, optional<RET_VAL>>::type
          try_consume(PARAMS... i_params)
        {
            return try_consume_impl(std::is_void<RET_VAL>(), std::forward<PARAMS>(i_params)...);
        }

        /** If the queue is not empty, invokes the first function object of the queue and then deletes it
            from the queue. Otherwise no operation is performed. The consume operation is performed using
            the provided consume_operation object.

            @param i_consume object to use for the consume operation
            @param i_params parameters to be forwarded to the function object
            @return If RET_VAL is void, the return value is a boolean indicating whether a callable object was consumed.
                Otherwise the return value is an optional that contains the value returned by the callable object, or
                an empty optional in case the queue was empty.

            This function is not reentrant: if the callable object accesses in any way this queue, the behavior
            is undefined. Use conc_function_queue::try_reentrant_consume if you are not sure about what the callable object may do.

            \b Throws: unspecified
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            \snippet conc_func_queue_examples.cpp conc_function_queue try_consume example 2 */
        typename std::conditional<std::is_void<RET_VAL>::value, bool, optional<RET_VAL>>::type
          try_consume(consume_operation & i_consume, PARAMS... i_params)
        {
            return try_consume_impl_cached(
              std::is_void<RET_VAL>(), i_consume, std::forward<PARAMS>(i_params)...);
        }

        /** If the queue is not empty, invokes the first function object of the queue and then deletes it
            from the queue. Otherwise no operation is performed.

            @param i_params parameters to be forwarded to the function object
            @return If RET_VAL is void, the return value is a boolean indicating whether a callable object was consumed.
                Otherwise the return value is an optional that contains the value returned by the callable object, or
                an empty optional in case the queue was empty.

            This function is reentrant: the callable object can access in any way this queue.

            \b Throws: unspecified
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            \snippet conc_func_queue_examples.cpp conc_function_queue try_reentrant_consume example 1 */
        typename std::conditional<std::is_void<RET_VAL>::value, bool, optional<RET_VAL>>::type
          try_reentrant_consume(PARAMS... i_params)
        {
            return try_reentrant_consume_impl(
              std::is_void<RET_VAL>(), std::forward<PARAMS>(i_params)...);
        }

        /** If the queue is not empty, invokes the first function object of the queue and then deletes it
            from the queue. Otherwise no operation is performed. The consume operation is performed using
            the provided consume_operation object.

            @param i_consume object to use for the consume operation
            @param i_params parameters to be forwarded to the function object
            @return If RET_VAL is void, the return value is a boolean indicating whether a callable object was consumed.
                Otherwise the return value is an optional that contains the value returned by the callable object, or
                an empty optional in case the queue was empty.

            This function is reentrant: the callable object can access in any way this queue.

            \b Throws: unspecified
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            \snippet conc_func_queue_examples.cpp conc_function_queue try_reentrant_consume example 2 */
        typename std::conditional<std::is_void<RET_VAL>::value, bool, optional<RET_VAL>>::type
          try_reentrant_consume(reentrant_consume_operation & i_consume, PARAMS... i_params)
        {
            return try_reentrant_consume_impl_cached(
              std::is_void<RET_VAL>(), i_consume, std::forward<PARAMS>(i_params)...);
        }

        /** Waits until the queue is not empty, then invokes the first function object of the queue and deletes it from the queue.

            @param i_params parameters to be forwarded to the function object
            @return If RET_VAL is void, the return value is a boolean indicating whether a callable object was consumed.
                Otherwise the return value is an optional that contains the value returned by the callable object. It is
                false, or an empty optional, only if the queue is empty and \ref close has been called.

            This function is not reentrant: if the callable object accesses in any way this queue, the behavior
            is undefined. The mutex of the queue is locked during the invocation, so the other threads can't use the queue. Use
            conc_function_queue::reentrant_consume to avoid this.
            To stop the threads that wait, use \ref close.
            See conc_heter_queue for the details about waiting.

            \b Throws: unspecified
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            \snippet conc_func_queue_examples.cpp conc_function_queue consume example 1 */
        typename std::conditional<std::is_void<RET_VAL>::value, bool, optional<RET_VAL>>::type
          consume(PARAMS... i_params)
        {
            return try_consume_waited_impl(
              std::is_void<RET_VAL>(),
              m_queue.start_consume(),
              std::forward<PARAMS>(i_params)...);
        }

        /** Like conc_function_queue::try_consume, but if the queue is empty waits at most for the specified duration.

            @param i_timeout maximum duration of the wait. If it is zero or negative this function does not wait.
            @param i_params parameters to be forwarded to the function object
            @return If RET_VAL is void, the return value is a boolean indicating whether a callable object was consumed.
                Otherwise the return value is an optional that contains the value returned by the callable object, or
                an empty optional in case the queue was empty until the timeout, or until it was closed.

            See conc_function_queue::consume for the reentrancy and the exceptions.

            \snippet conc_func_queue_examples.cpp conc_function_queue try_consume_for example 1 */
        template <typename REP, typename PERIOD>
        typename std::conditional<std::is_void<RET_VAL>::value, bool, optional<RET_VAL>>::type
          try_consume_for(
            const std::chrono::duration<REP, PERIOD> & i_timeout, PARAMS... i_params)
        {
            return try_consume_waited_impl(
              std::is_void<RET_VAL>(),
              m_queue.try_start_consume_for(i_timeout),
              std::forward<PARAMS>(i_params)...);
        }

        /** Like conc_function_queue::try_consume, but if the queue is empty waits at most until the specified time.

            @param i_deadline time after which this function stops waiting. If it is in the past this function does not wait.
            @param i_params parameters to be forwarded to the function object
            @return If RET_VAL is void, the return value is a boolean indicating whether a callable object was consumed.
                Otherwise the return value is an optional that contains the value returned by the callable object, or
                an empty optional in case the queue was empty until the timeout, or until it was closed.

            See conc_function_queue::consume for the reentrancy and the exceptions.

            \snippet conc_func_queue_examples.cpp conc_function_queue try_consume_until example 1 */
        template <typename CLOCK, typename DURATION>
        typename std::conditional<std::is_void<RET_VAL>::value, bool, optional<RET_VAL>>::type
          try_consume_until(
            const std::chrono::time_point<CLOCK, DURATION> & i_deadline, PARAMS... i_params)
        {
            return try_consume_waited_impl(
              std::is_void<RET_VAL>(),
              m_queue.try_start_consume_until(i_deadline),
              std::forward<PARAMS>(i_params)...);
        }

        /** Waits until the queue is not empty, then invokes the first function object of the queue and deletes it from the queue.

            @param i_params parameters to be forwarded to the function object
            @return If RET_VAL is void, the return value is a boolean indicating whether a callable object was consumed.
                Otherwise the return value is an optional that contains the value returned by the callable object. It is
                false, or an empty optional, only if the queue is empty and \ref close has been called.

            This function is reentrant: the callable object can access in any way this queue. The mutex of the queue is not locked
            during the invocation.
            To stop the threads that wait, use \ref close.
            See conc_heter_queue for the details about waiting.

            \b Throws: unspecified
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects).

            \snippet conc_func_queue_examples.cpp conc_function_queue reentrant_consume example 1 */
        typename std::conditional<std::is_void<RET_VAL>::value, bool, optional<RET_VAL>>::type
          reentrant_consume(PARAMS... i_params)
        {
            return try_consume_waited_impl(
              std::is_void<RET_VAL>(),
              m_queue.start_reentrant_consume(),
              std::forward<PARAMS>(i_params)...);
        }

        /** Like conc_function_queue::try_reentrant_consume, but if the queue is empty waits at most for the specified duration.

            @param i_timeout maximum duration of the wait. If it is zero or negative this function does not wait.
            @param i_params parameters to be forwarded to the function object
            @return If RET_VAL is void, the return value is a boolean indicating whether a callable object was consumed.
                Otherwise the return value is an optional that contains the value returned by the callable object, or
                an empty optional in case the queue was empty until the timeout, or until it was closed.

            See conc_function_queue::reentrant_consume for the reentrancy and the exceptions.

            \snippet conc_func_queue_examples.cpp conc_function_queue try_reentrant_consume_for example 1 */
        template <typename REP, typename PERIOD>
        typename std::conditional<std::is_void<RET_VAL>::value, bool, optional<RET_VAL>>::type
          try_reentrant_consume_for(
            const std::chrono::duration<REP, PERIOD> & i_timeout, PARAMS... i_params)
        {
            return try_consume_waited_impl(
              std::is_void<RET_VAL>(),
              m_queue.try_start_reentrant_consume_for(i_timeout),
              std::forward<PARAMS>(i_params)...);
        }

        /** Like conc_function_queue::try_reentrant_consume, but if the queue is empty waits at most until the specified time.

            @param i_deadline time after which this function stops waiting. If it is in the past this function does not wait.
            @param i_params parameters to be forwarded to the function object
            @return If RET_VAL is void, the return value is a boolean indicating whether a callable object was consumed.
                Otherwise the return value is an optional that contains the value returned by the callable object, or
                an empty optional in case the queue was empty until the timeout, or until it was closed.

            See conc_function_queue::reentrant_consume for the reentrancy and the exceptions.

            \snippet conc_func_queue_examples.cpp conc_function_queue try_reentrant_consume_until example 1 */
        template <typename CLOCK, typename DURATION>
        typename std::conditional<std::is_void<RET_VAL>::value, bool, optional<RET_VAL>>::type
          try_reentrant_consume_until(
            const std::chrono::time_point<CLOCK, DURATION> & i_deadline, PARAMS... i_params)
        {
            return try_consume_waited_impl(
              std::is_void<RET_VAL>(),
              m_queue.try_start_reentrant_consume_until(i_deadline),
              std::forward<PARAMS>(i_params)...);
        }

        /** Deletes all the callable objects in the queue. This function is disabled at compile-time if ERASURE is function_manual_clear.

            \n<b> Effects on iterators </b>: all the iterators are invalidated
            \n\b Throws: nothing
            \n\b Complexity: linear.

        \snippet conc_func_queue_examples.cpp conc_function_queue clear example 1 */
        template <
          function_type_erasure ERASURE_                                     = ERASURE,
          typename std::enable_if<ERASURE_ != function_manual_clear>::type * = nullptr>
        void clear() noexcept
        {
            auto erasure = ERASURE;
            if (erasure == function_manual_clear)
            {
                DENSITY_ASSUME(false);
            }
            else
            {
                m_queue.clear();
            }
        }

        /** Returns whether this container is empty */
        bool empty() noexcept { return m_queue.empty(); }

        /** Closes the queue: from now on no function waits for a callable object. The threads that are waiting are woken. The
            callable objects that are in the queue are not lost, and can still be consumed.

            See conc_heter_queue::close for a detailed description.

            \n <b>Throws</b>: Nothing.

            \snippet conc_func_queue_examples.cpp conc_function_queue close example 1 */
        void close() noexcept { m_queue.close(); }

        /** Returns whether \ref close has been called.

            \n <b>Throws</b>: Nothing. */
        bool is_closed() const noexcept { return m_queue.is_closed(); }

        /** Takes all the callable objects, without waiting. The mutex is locked only once, for a short and constant time, while the
            consume functions lock it once or twice for every callable object.
            @return a function_queue containing all the callable objects that were in this queue, in the same order. It is empty if this
                queue was empty, or if a reentrant put or consume is in progress.

            See conc_heter_queue::try_take_all for a detailed description.

            \n <b>Throws</b>: nothing, if the copy constructor of the allocator doesn't.

            \snippet conc_func_queue_examples.cpp conc_function_queue try_take_all example 1

            If a callable object throws, it remains in the returned queue. To discard it and continue with the others, use the
            overload of function_queue::try_consume that has a consume_operation as parameter:

            \snippet conc_func_queue_examples.cpp conc_function_queue try_take_all example 2

            If ERASURE is function_manual_clear a callable object can't be discarded, and the returned queue must be empty when it is
            destroyed, like every other function queue. */
        function_queue<RET_VAL(PARAMS...), ALLOCATOR_TYPE, ERASURE>
          try_take_all() noexcept(std::is_nothrow_copy_constructible<ALLOCATOR_TYPE>::value)
        {
            return function_queue<RET_VAL(PARAMS...), ALLOCATOR_TYPE, ERASURE>(m_queue.try_take_all());
        }

        /** Takes all the callable objects, waiting until there is at least one and no reentrant put or consume is in progress.
            @return a function_queue containing all the callable objects that were in this queue, in the same order. It is empty only
                if this queue is empty and \ref close has been called.

            See conc_heter_queue::take_all for the preconditions and a detailed description.

            \n <b>Throws</b>: nothing, if the copy constructor of the allocator doesn't.

            \snippet conc_func_queue_examples.cpp conc_function_queue take_all example 1 */
        function_queue<RET_VAL(PARAMS...), ALLOCATOR_TYPE, ERASURE>
          take_all() noexcept(std::is_nothrow_copy_constructible<ALLOCATOR_TYPE>::value)
        {
            return function_queue<RET_VAL(PARAMS...), ALLOCATOR_TYPE, ERASURE>(m_queue.take_all());
        }

        /** Like take_all, but waits at most for the specified duration.
            @param i_timeout maximum duration of the wait. If it is zero or negative this function does not wait.
            @return a function_queue containing all the callable objects. It is empty if they could not be taken before the
                timeout, or before the queue was closed.

            See conc_heter_queue::take_all for the preconditions and a detailed description.

            \n <b>Throws</b>: nothing, if the copy constructor of the allocator doesn't.

            \snippet conc_func_queue_examples.cpp conc_function_queue try_take_all_for example 1 */
        template <typename REP, typename PERIOD>
        function_queue<RET_VAL(PARAMS...), ALLOCATOR_TYPE, ERASURE>
          try_take_all_for(const std::chrono::duration<REP, PERIOD> & i_timeout) noexcept(
            std::is_nothrow_copy_constructible<ALLOCATOR_TYPE>::value)
        {
            return function_queue<RET_VAL(PARAMS...), ALLOCATOR_TYPE, ERASURE>(
              m_queue.try_take_all_for(i_timeout));
        }

        /** Like take_all, but waits at most until the specified time.
            @param i_deadline time after which this function stops waiting. If it is in the past this function does not wait.
            @return a function_queue containing all the callable objects. It is empty if they could not be taken before
                i_deadline, or before the queue was closed.

            See conc_heter_queue::take_all for the preconditions and a detailed description.

            \n <b>Throws</b>: nothing, if the copy constructor of the allocator doesn't.

            \snippet conc_func_queue_examples.cpp conc_function_queue try_take_all_until example 1 */
        template <typename CLOCK, typename DURATION>
        function_queue<RET_VAL(PARAMS...), ALLOCATOR_TYPE, ERASURE>
          try_take_all_until(const std::chrono::time_point<CLOCK, DURATION> & i_deadline) noexcept(
            std::is_nothrow_copy_constructible<ALLOCATOR_TYPE>::value)
        {
            return function_queue<RET_VAL(PARAMS...), ALLOCATOR_TYPE, ERASURE>(
              m_queue.try_take_all_until(i_deadline));
        }

      private:
        /** \internal - consume_impl - non-void return type. i_consume must be non-empty */
        template <typename CONSUME>
        static RET_VAL consume_impl(std::false_type, CONSUME && i_consume, PARAMS... i_params)
        {
            RET_VAL result = i_consume.complete_type().align_invoke_destroy(
              i_consume.unaligned_element_ptr(), std::forward<PARAMS>(i_params)...);
            i_consume.commit_nodestroy();
            return result;
        }

        /** \internal - consume_impl - void return type. i_consume must be non-empty */
        template <typename CONSUME>
        static void consume_impl(std::true_type, CONSUME && i_consume, PARAMS... i_params)
        {
            i_consume.complete_type().align_invoke_destroy(
              i_consume.unaligned_element_ptr(), std::forward<PARAMS>(i_params)...);
            i_consume.commit_nodestroy();
        }

        /** \internal - try_consume_waited_impl - non-void return type. i_consume may be empty */
        template <typename CONSUME>
        static optional<RET_VAL>
          try_consume_waited_impl(std::false_type, CONSUME && i_consume, PARAMS... i_params)
        {
            if (!i_consume)
                return optional<RET_VAL>();
            return optional<RET_VAL>(consume_impl(
              std::false_type(), std::move(i_consume), std::forward<PARAMS>(i_params)...));
        }

        /** \internal - try_consume_waited_impl - void return type. i_consume may be empty */
        template <typename CONSUME>
        static bool
          try_consume_waited_impl(std::true_type, CONSUME && i_consume, PARAMS... i_params)
        {
            if (!i_consume)
                return false;
            consume_impl(std::true_type(), std::move(i_consume), std::forward<PARAMS>(i_params)...);
            return true;
        }

        /** \internal - try_consume_impl - non-void return type, temporary consume_operation */
        optional<RET_VAL> try_consume_impl(std::false_type, PARAMS... i_params)
        {
            if (auto cons = m_queue.try_start_consume())
            {
                auto && result = cons.complete_type().align_invoke_destroy(
                  cons.unaligned_element_ptr(), std::forward<PARAMS>(i_params)...);
                cons.commit_nodestroy();
                return optional<RET_VAL>(std::move(result));
            }
            else
            {
                return optional<RET_VAL>();
            }
        }

        /** \internal - try_consume_impl - void return type, temporary consume_operation */
        bool try_consume_impl(std::true_type, PARAMS... i_params)
        {
            if (auto cons = m_queue.try_start_consume())
            {
                cons.complete_type().align_invoke_destroy(
                  cons.unaligned_element_ptr(), std::forward<PARAMS>(i_params)...);
                cons.commit_nodestroy();
                return true;
            }
            else
            {
                return false;
            }
        }

        /** \internal - try_consume_impl_cached - non-void return type, cached consume_operation */
        optional<RET_VAL> try_consume_impl_cached(
          std::false_type, consume_operation & i_consume, PARAMS... i_params)
        {
            if (m_queue.try_start_consume(i_consume))
            {
                auto && result = i_consume.complete_type().align_invoke_destroy(
                  i_consume.unaligned_element_ptr(), std::forward<PARAMS>(i_params)...);
                i_consume.commit_nodestroy();
                return optional<RET_VAL>(std::move(result));
            }
            else
            {
                return optional<RET_VAL>();
            }
        }

        /** \internal - try_consume_impl_cached - void return type, cached consume_operation */
        bool
          try_consume_impl_cached(std::true_type, consume_operation & i_consume, PARAMS... i_params)
        {
            if (m_queue.try_start_consume(i_consume))
            {
                i_consume.complete_type().align_invoke_destroy(
                  i_consume.unaligned_element_ptr(), std::forward<PARAMS>(i_params)...);
                i_consume.commit_nodestroy();
                return true;
            }
            else
            {
                return false;
            }
        }

        /** \internal - try_reentrant_consume_impl - non-void return type, temporary consume_operation */
        optional<RET_VAL> try_reentrant_consume_impl(std::false_type, PARAMS... i_params)
        {
            if (auto cons = m_queue.try_start_reentrant_consume())
            {
                auto && result = cons.complete_type().align_invoke_destroy(
                  cons.unaligned_element_ptr(), std::forward<PARAMS>(i_params)...);
                cons.commit_nodestroy();
                return optional<RET_VAL>(std::move(result));
            }
            else
            {
                return optional<RET_VAL>();
            }
        }

        /** \internal - try_reentrant_consume_impl - void return type, temporary consume_operation */
        bool try_reentrant_consume_impl(std::true_type, PARAMS... i_params)
        {
            if (auto cons = m_queue.try_start_reentrant_consume())
            {
                cons.complete_type().align_invoke_destroy(
                  cons.unaligned_element_ptr(), std::forward<PARAMS>(i_params)...);
                cons.commit_nodestroy();
                return true;
            }
            else
            {
                return false;
            }
        }

        /** \internal - try_reentrant_consume_impl_cached - non-void return type, cached consume_operation */
        optional<RET_VAL> try_reentrant_consume_impl_cached(
          std::false_type, reentrant_consume_operation & i_consume, PARAMS... i_params)
        {
            if (m_queue.try_start_reentrant_consume(i_consume))
            {
                auto && result = i_consume.complete_type().align_invoke_destroy(
                  i_consume.unaligned_element_ptr(), std::forward<PARAMS>(i_params)...);
                i_consume.commit_nodestroy();
                return optional<RET_VAL>(std::move(result));
            }
            else
            {
                return optional<RET_VAL>();
            }
        }

        /** \internal - try_reentrant_consume_impl_cached - void return type, cached consume_operation */
        bool try_reentrant_consume_impl_cached(
          std::true_type, reentrant_consume_operation & i_consume, PARAMS... i_params)
        {
            if (m_queue.try_start_reentrant_consume(i_consume))
            {
                i_consume.complete_type().align_invoke_destroy(
                  i_consume.unaligned_element_ptr(), std::forward<PARAMS>(i_params)...);
                i_consume.commit_nodestroy();
                return true;
            }
            else
            {
                return false;
            }
        }
    };

} // namespace density
