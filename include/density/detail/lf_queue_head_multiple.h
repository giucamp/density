
//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2018.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

#pragma once

namespace density
{
    namespace detail
    {
        /** \internal Class template that implements consume operations with multiple producers */
        template <typename RUNTIME_TYPE, typename ALLOCATOR_TYPE, typename QUEUE_TAIL>
        class LFQueue_Head<RUNTIME_TYPE, ALLOCATOR_TYPE, concurrency_multiple, QUEUE_TAIL>
            : protected QUEUE_TAIL
        {
          private:
            using Base = QUEUE_TAIL;

          protected:
            using ControlBlock = typename Base::ControlBlock;

            /** Memory order used to read the state of the blocks during an iteration. The ordered consume needs
                an acquire: if an element is observed as committed, all the elements committed before it must be
                observed as committed too. */
            constexpr static std::memory_order s_iteration_order =
              Base::s_ordered_consume ? mem_acquire : mem_relaxed;

            constexpr LFQueue_Head() noexcept {}

            constexpr LFQueue_Head(ALLOCATOR_TYPE && i_allocator) noexcept
                : Base(std::move(i_allocator))
            {
            }

            constexpr LFQueue_Head(const ALLOCATOR_TYPE & i_allocator) noexcept : Base(i_allocator)
            {
            }

            /* pass-through constructors for the spin locking queues. The 3th parameter should be 
                true_type for multiple producer queues. */
            template <typename BUSY_WAIT>
            constexpr LFQueue_Head(
              ALLOCATOR_TYPE && i_allocator, BUSY_WAIT && i_busy_wait, std::true_type) noexcept
                : Base(std::move(i_allocator), std::forward<BUSY_WAIT>(i_busy_wait))
            {
            }
            template <typename BUSY_WAIT>
            constexpr LFQueue_Head(
              const ALLOCATOR_TYPE & i_allocator, BUSY_WAIT && i_busy_wait, std::true_type) noexcept
                : Base(i_allocator, std::forward<BUSY_WAIT>(i_busy_wait))
            {
            }
            template <typename BUSY_WAIT>
            constexpr LFQueue_Head(
              ALLOCATOR_TYPE && i_allocator, BUSY_WAIT &&, std::false_type) noexcept
                : Base(std::move(i_allocator))
            {
            }
            template <typename BUSY_WAIT>
            constexpr LFQueue_Head(
              const ALLOCATOR_TYPE & i_allocator, BUSY_WAIT &&, std::false_type) noexcept
                : Base(i_allocator)
            {
            }

            LFQueue_Head(LFQueue_Head && i_source) noexcept : LFQueue_Head()
            {
                swap(*this, i_source);
            }

            LFQueue_Head & operator=(LFQueue_Head && i_source) noexcept
            {
                swap(*this, i_source);
                return *this;
            }

            // this function is not required to be thread-safe
            friend void swap(LFQueue_Head & i_first, LFQueue_Head & i_second) noexcept
            {
                // swap the base
                swap(static_cast<Base &>(i_first), static_cast<Base &>(i_second));

                // swap the head
                auto const tmp = i_second.m_head.load();
                i_second.m_head.store(i_first.m_head.load());
                i_first.m_head.store(tmp);
            }

            struct Consume
            {
                LFQueue_Head * m_queue =
                  nullptr; /**< Owning queue if the Consume is not empty, undefined otherwise. */
                ControlBlock * m_control =
                  nullptr; /**< Currently pinned control block. Independent from the empty-ness of the Consume */
                uintptr_t m_next_ptr =
                  0; /**< m_next member of the ControlBox of the element being consumed. The Consume is empty if and
                          only if m_next_ptr <= LfQueue_AllFlags */
                ControlBlock * m_begin_head =
                  nullptr; /**< Value m_head had when the current iteration started (set by
                       begin_iteration). Used to tell a genuine null-terminator apart from a
                       block that was consumed and zeroed by other consumers after this
                       iteration began: the latter implies that m_head has advanced since. */
                ControlBlock * m_begin_pin =
                  nullptr; /**< If not null, address in the page of m_begin_head, that is still pinned
                       even if the iteration has moved to another page. Without this pin the page could
                       be recycled, and m_head could be again equal to m_begin_head after having advanced
                       (ABA problem). */

                Consume() noexcept = default;

                Consume(const Consume &) = delete;
                Consume & operator=(const Consume &) = delete;

                Consume(Consume && i_source) noexcept
                    : m_queue(i_source.m_queue), m_control(i_source.m_control),
                      m_next_ptr(i_source.m_next_ptr), m_begin_head(i_source.m_begin_head),
                      m_begin_pin(i_source.m_begin_pin)
                {
                    i_source.m_control   = nullptr;
                    i_source.m_next_ptr  = 0;
                    i_source.m_begin_pin = nullptr;
                }

                Consume & operator=(Consume && i_source) noexcept
                {
                    swap(i_source);
                    return *this;
                }

                bool empty() const noexcept
                {
                    if (m_next_ptr > LfQueue_AllFlags)
                    {
                        DENSITY_ASSERT_INTERNAL(
                          m_next_ptr >= ALLOCATOR_TYPE::page_alignment, m_next_ptr);
                    }
                    return m_next_ptr <= LfQueue_AllFlags;
                }

                bool external() const noexcept { return (m_next_ptr & LfQueue_External) != 0; }

                ~Consume()
                {
                    end_iteration();
                    if (m_control != nullptr)
                    {
                        m_queue->ALLOCATOR_TYPE::unpin_page(m_control);
                    }
                }

                void swap(Consume & i_other) noexcept
                {
                    using std::swap;
                    swap(m_queue, i_other.m_queue);
                    swap(m_control, i_other.m_control);
                    swap(m_next_ptr, i_other.m_next_ptr);
                    swap(m_begin_head, i_other.m_begin_head);
                    swap(m_begin_pin, i_other.m_begin_pin);
                }

                /** Unpins the page of m_begin_head, if the iteration has left it */
                void end_iteration() noexcept
                {
                    if (m_begin_pin != nullptr)
                    {
                        m_queue->ALLOCATOR_TYPE::unpin_page(m_begin_pin);
                        m_begin_pin = nullptr;
                    }
                }

                /** Moves to the first block of the queue.
                    @return whether the page that was pinned by m_control before the call has remained pinned */
                bool begin_iteration(LFQueue_Head * i_queue) noexcept
                {
                    bool same_pin = true;

                    DENSITY_ASSUME_ALIGNED(m_control, Base::s_alloc_granularity);

                    end_iteration();

                    ControlBlock * head = i_queue->m_head.load();
                    DENSITY_ASSUME_ALIGNED(head, Base::s_alloc_granularity);

                    if (head == nullptr)
                    {
                        head = init_head(i_queue);
                        if (head == nullptr)
                        {
                            m_next_ptr = 0;
                            return same_pin;
                        }
                    }

                    for (;;)
                    {
                        while (!Base::same_page(m_control, head))
                        {
                            DENSITY_ASSUME(m_control != head);

                            i_queue->ALLOCATOR_TYPE::pin_page(head);

                            if (m_control != nullptr)
                            {
                                i_queue->ALLOCATOR_TYPE::unpin_page(m_control);
                            }

                            m_control = head;
                            same_pin  = false;

                            head = i_queue->m_head.load();
                            DENSITY_ASSUME_ALIGNED(head, Base::s_alloc_granularity);
                        }

                        m_queue      = i_queue;
                        m_control    = static_cast<ControlBlock *>(head);
                        m_begin_head = head;
                        m_next_ptr   = raw_atomic_load(&m_control->m_next, s_iteration_order);
                        if (m_next_ptr == 0)
                        {
                            /* A zero may be the genuine end of the queue, or the effect of
                                another consumer that has advanced m_head past this block and
                                then zeroed it, in the window between our (re)load of m_head
                                and the load of m_next. advance_head updates m_head before
                                zeroing, and this page can't be recycled while we pin it, so
                                if m_head still equals this block the zero is genuine.
                                Without this check a consumer could observe an empty queue
                                while committed unconsumed elements are present. */
                            auto const updated_head = i_queue->m_head.load();
                            if (updated_head != head)
                            {
                                head = updated_head;
                                DENSITY_ASSUME_ALIGNED(head, Base::s_alloc_granularity);
                                continue;
                            }
                        }
                        DENSITY_ASSERT_INTERNAL(
                          empty() || m_next_ptr >= ALLOCATOR_TYPE::page_alignment);
                        return same_pin;
                    }
                }

                bool is_queue_empty(const LFQueue_Head * i_queue) noexcept
                {
                    // we may do changes to the queue which are not observable from outside
                    return is_queue_empty(const_cast<LFQueue_Head *>(i_queue));
                }

                bool is_queue_empty(LFQueue_Head * i_queue) noexcept
                {
                    DENSITY_ASSERT_INTERNAL(empty());

                    begin_iteration(i_queue);
                    while (!empty())
                    {
                        if (
                          (m_next_ptr & (LfQueue_Busy | LfQueue_Dead | LfQueue_InvalidNextPage)) ==
                          0)
                        {
                            end_iteration();
                            return false;
                        }
                        move_next();
                    }
                    end_iteration();
                    return true;
                }

                /** Moves to the next block.
                    @return true if the iteration has moved to the next block, false if it has been restarted
                        from the first block, because the current one has been consumed by another thread */
                bool move_next() noexcept
                {
                    DENSITY_ASSERT_INTERNAL(!empty(), m_next_ptr);

                    DENSITY_ASSUME_ALIGNED(m_control, Base::s_alloc_granularity);

                    auto next = reinterpret_cast<ControlBlock *>(m_next_ptr & ~LfQueue_AllFlags);
                    if (!Base::same_page(m_control, next))
                    {
                        DENSITY_ASSUME(next != nullptr);
                        m_queue->ALLOCATOR_TYPE::pin_page(next);

                        /* The next page may have been consumed, deallocated and recycled (even by another queue)
                            before we pinned it. This is not possible if, after the pin, m_head is still in one of
                            these pages:
                            - the current one or the one in which the iteration began: they are pinned, so they
                                have not been recycled, and m_head has still to pass through the next page.
                            - the next one: it is now in the queue, and it can't be recycled until we unpin it.
                            Checking that the current control block has not been zeroed is not enough: the consumer
                            that moves m_head to the next page zeroes the control block only after, and in the
                            meanwhile the other consumers may retire the next page. */
                        auto const head = m_queue->m_head.load();
                        bool const is_next_alive =
                          Base::same_page(head, m_control) || Base::same_page(head, next) ||
                          (m_begin_pin != nullptr && Base::same_page(head, m_begin_pin));

                        /* The page in which the iteration began remains pinned until the end of the
                            iteration (see m_begin_pin). */
                        if (m_begin_pin == nullptr && Base::same_page(m_control, m_begin_head))
                            m_begin_pin = m_control;
                        else
                            m_queue->ALLOCATOR_TYPE::unpin_page(m_control);

                        if (!is_next_alive)
                        {
                            m_control = next;
                            begin_iteration(m_queue);
                            return false;
                        }
                    }

                    m_control  = next;
                    m_next_ptr = raw_atomic_load(&m_control->m_next, s_iteration_order);
                    if (m_next_ptr == 0 && m_queue->m_head.load() != m_begin_head)
                    {
                        /* This block may have been consumed and zeroed by other consumers
                            after this iteration began. In that case m_head has necessarily
                            advanced since begin_iteration stored m_begin_head, because any
                            block this iteration visits is at or after m_begin_head, and
                            blocks are zeroed only after m_head has been advanced past them.
                            Conversely, if m_head still equals m_begin_head, no block this
                            iteration can visit has been zeroed, and the zero is the genuine
                            end of the queue (this also guarantees termination: we restart
                            only if m_head has actually moved). */
                        begin_iteration(m_queue);
                        return false;
                    }
                    DENSITY_ASSERT_INTERNAL(
                      empty() || m_next_ptr >= ALLOCATOR_TYPE::page_alignment);
                    return true;
                }

                /** Elements skipped by start_consume_impl. The blocks can be accessed only while their pages are
                    pinned. The page in which the iteration began and the page of m_control are always pinned. For the
                    other pages the last block of the page in the array has a dedicated pin. */
                struct SkippedPuts : LfQueue_SkippedPuts
                {
                    uint64_t m_pins = 0; /**< bit mask of the blocks that have a pin */
                    static_assert(LfQueue_SkippedPuts::s_capacity <= 64, "");
                };

                /** Keeps only the first i_count skipped elements */
                void truncate_skipped_puts(SkippedPuts & i_skipped, uint32_t i_count) noexcept
                {
                    DENSITY_ASSERT_INTERNAL(i_count < LfQueue_SkippedPuts::s_capacity);
                    for (uint32_t i = i_count; (i_skipped.m_pins >> i_count) != 0 && i < i_skipped.m_count;
                         i++)
                    {
                        if (i_skipped.m_pins & (uint64_t(1) << i))
                        {
                            m_queue->ALLOCATOR_TYPE::unpin_page(i_skipped.m_blocks[i]);
                            i_skipped.m_pins &= ~(uint64_t(1) << i);
                        }
                    }
                    i_skipped.truncate(i_count);
                }

                /** Must be called before moving from m_control to the next block. If the next block is in another
                    page, and the current page contains skipped elements, keeps it pinned. */
                void keep_skipped_puts_pinned(SkippedPuts & i_skipped) noexcept
                {
                    auto const next = reinterpret_cast<ControlBlock *>(m_next_ptr & ~LfQueue_AllFlags);
                    if (
                      !Base::same_page(m_control, next) && !Base::same_page(m_control, m_begin_head) &&
                      Base::same_page(m_control, i_skipped.m_blocks[i_skipped.m_count - 1]))
                    {
                        m_queue->ALLOCATOR_TYPE::pin_page(m_control);
                        i_skipped.m_pins |= uint64_t(1) << (i_skipped.m_count - 1);
                    }
                }

                /** m_control is consumable, but some elements before it were being produced when the iteration has
                    skipped them. This function reads them again: if any of them has been committed in the
                    meanwhile, m_control and m_next_ptr move back to it, and the elements before it are read once
                    more. On exit all the elements in i_skipped have been read, and found not consumable, after
                    m_control has been found consumable. */
                DENSITY_NO_INLINE void recheck_skipped_puts(SkippedPuts & i_skipped) noexcept
                {
                    for (uint32_t i = 0; i < i_skipped.m_count;)
                    {
                        auto const block    = i_skipped.m_blocks[i];
                        auto const next_ptr = raw_atomic_load(&block->m_next, s_iteration_order);
                        if (
                          next_ptr > LfQueue_AllFlags &&
                          (next_ptr & (LfQueue_Busy | LfQueue_Dead | LfQueue_InvalidNextPage)) == 0)
                        {
                            if (!Base::same_page(m_control, block))
                            {
                                m_queue->ALLOCATOR_TYPE::pin_page(block);
                                m_queue->ALLOCATOR_TYPE::unpin_page(m_control);
                            }
                            m_control  = block;
                            m_next_ptr = next_ptr;
                            truncate_skipped_puts(i_skipped, i);
                            i = 0;
                        }
                        else
                        {
                            i++;
                        }
                    }
                }

                /** Tries to start a consume operation. The Consume must be initially empty.
                    If there are no consumable elements, the Consume remains empty (m_next_ptr <= LfQueue_AllFlags).
                    Otherwise m_next_ptr is the value to set on the ControlBox to commit the consume
                    (it has the LfQueue_Dead flag).

                    If s_ordered_consume is true, the elements are consumed in order. The iteration skips the
                    elements that are still being produced, but any of them may be committed after we have
                    skipped it, and before the consumable element we find is committed. So we remember the elements
                    we have skipped, and we read them again when we find a consumable element (see
                    recheck_skipped_puts). If they are too many we iterate again from the beginning, and we consume
                    the element if it is again the first consumable one. The elements that other threads are
                    consuming don't need to be read again, and there is nothing to check when the iteration gets to
                    the end of the queue. */
                void start_consume_impl(LFQueue_Head * i_queue) noexcept
                {
                    DENSITY_ASSERT_INTERNAL(empty());

                    // elements still being produced skipped by the current iteration
                    SkippedPuts skipped;

                    /* Used only if skipped overflows: first consumable element found by the previous iteration. It
                        is comparable with m_control only while its page is pinned, otherwise the page may have been
                        recycled. If candidate_pin is not null, the page has a dedicated pin. Otherwise it is the page
                        in which the current iteration began, which is pinned until the end of the iteration. */
                    ControlBlock * candidate     = nullptr;
                    ControlBlock * candidate_pin = nullptr;

                    begin_iteration(i_queue);
                    while (!empty())
                    {
                        bool same_iteration = true;
                        if (
                          (m_next_ptr & (LfQueue_Busy | LfQueue_Dead | LfQueue_InvalidNextPage)) ==
                          0)
                        {
                            if (
                              ConstConditional(Base::s_ordered_consume) && !skipped.empty() &&
                              m_control != candidate)
                            {
                                if (!skipped.m_overflow)
                                {
                                    recheck_skipped_puts(skipped);
                                }
                                else
                                {
                                    if (candidate_pin != nullptr)
                                    {
                                        i_queue->ALLOCATOR_TYPE::unpin_page(candidate_pin);
                                        candidate_pin = nullptr;
                                    }

                                    candidate = m_control;
                                    if (!Base::same_page(candidate, i_queue->m_head.load()))
                                    {
                                        i_queue->ALLOCATOR_TYPE::pin_page(candidate);
                                        candidate_pin = candidate;
                                    }

                                    truncate_skipped_puts(skipped, 0);
                                    if (!begin_iteration(i_queue) && candidate_pin == nullptr)
                                        candidate = nullptr;
                                    continue;
                                }
                            }

                            /* We try to set the flags LfQueue_Consuming on it */
                            if (raw_atomic_compare_exchange_strong(
                                  &m_control->m_next,
                                  &m_next_ptr,
                                  m_next_ptr | LfQueue_Consuming,
                                  mem_acquire,
                                  s_iteration_order))
                            {
                                m_next_ptr |= LfQueue_Dead;
                                break;
                            }
                            else
                            {
                                if (empty())
                                {
                                    begin_iteration(i_queue);
                                    same_iteration = false;
                                }
                            }
                        }
                        else if ((m_next_ptr & (LfQueue_Busy | LfQueue_Dead)) == LfQueue_Dead)
                        {
                            advance_head();
                        }
                        else if (
                          ConstConditional(Base::s_ordered_consume) &&
                          (m_next_ptr & LfQueue_Consuming) == LfQueue_Busy)
                        {
                            skipped.push(m_control);
                        }

                        if (same_iteration)
                        {
                            if (ConstConditional(Base::s_ordered_consume) && !skipped.empty())
                                keep_skipped_puts_pinned(skipped);
                            same_iteration = move_next();
                        }

                        if (ConstConditional(Base::s_ordered_consume) && !same_iteration)
                        {
                            truncate_skipped_puts(skipped, 0);
                            if (candidate_pin == nullptr)
                                candidate = nullptr;
                        }
                    }
                    end_iteration();

                    if (ConstConditional(Base::s_ordered_consume))
                    {
                        if (!skipped.empty())
                            truncate_skipped_puts(skipped, 0);
                        if (candidate_pin != nullptr)
                            i_queue->ALLOCATOR_TYPE::unpin_page(candidate_pin);
                    }
                }

#if DENSITY_DEBUG_INTERNAL
                void consume_dbg_checks()
                {
                    DENSITY_ASSERT_INTERNAL(!empty());
                    DENSITY_ASSERT_INTERNAL(
                      (m_next_ptr & (LfQueue_Busy | LfQueue_Dead | LfQueue_InvalidNextPage)) ==
                      LfQueue_Dead);
                    DENSITY_ASSERT_INTERNAL(
                      raw_atomic_load(&m_control->m_next, mem_relaxed) ==
                      m_next_ptr - LfQueue_Dead + LfQueue_Consuming);
                    DENSITY_ASSERT_INTERNAL(m_queue->ALLOCATOR_TYPE::get_pin_count(m_control) > 0);
                }
#endif

                /** Commits a consumed element. After the call the Consume is empty. */
                void commit_consume_impl() noexcept
                {
#if DENSITY_DEBUG_INTERNAL
                    consume_dbg_checks();
#endif

                    // remove LfQueue_Consuming and add LfQueue_Dead
                    raw_atomic_store(&m_control->m_next, m_next_ptr, mem_release);

                    clean_dead_elements();

                    m_next_ptr = 0;
                }

                void cancel_consume_impl() noexcept
                {
#if DENSITY_DEBUG_INTERNAL
                    consume_dbg_checks();
#endif

                    // remove LfQueue_Consuming, so that the element is consumable again
                    raw_atomic_store(&m_control->m_next, m_next_ptr - LfQueue_Dead, mem_release);
                    m_next_ptr = 0;
                }

                void clean_dead_elements() noexcept
                {
                    while ((m_next_ptr & (LfQueue_Busy | LfQueue_Dead)) == LfQueue_Dead)
                    {
                        advance_head();
                        move_next();
                    }
                    end_iteration();
                }

                /** If m_head equals to m_control advance it to the next block, zeroing the memory.
                    This function assumes that the current block is dead. */
                bool advance_head() const
                {
                    auto next = reinterpret_cast<ControlBlock *>(m_next_ptr & ~LfQueue_AllFlags);

                    auto expected = m_control;
                    if (m_queue->m_head.compare_exchange_strong(
                          expected, next, mem_seq_cst, mem_relaxed))
                    {
                        if (m_next_ptr & LfQueue_External)
                        {
                            auto const external_block = static_cast<ExternalBlock *>(
                              address_add(m_control, Base::s_element_min_offset));
                            m_queue->ALLOCATOR_TYPE::deallocate(
                              external_block->m_block,
                              external_block->m_size,
                              external_block->m_alignment);
                        }

                        bool const is_same_page = Base::same_page(m_control, next);
                        DENSITY_ASSERT_INTERNAL(
                          is_same_page != address_is_aligned(next, ALLOCATOR_TYPE::page_alignment));
                        DENSITY_ASSERT_INTERNAL(
                          !ConstConditional(Base::s_needs_end_control) ||
                          is_same_page == (m_control != Base::get_end_control_block(m_control)));

                        static_assert(offsetof(ControlBlock, m_next) == 0, "");

                        if (is_same_page)
                        {
                            if (Base::s_deallocate_zeroed_pages)
                            {
                                raw_atomic_store(&m_control->m_next, uintptr_t(0), mem_release);

                                auto const memset_dest =
                                  const_cast<uintptr_t *>(&m_control->m_next) + 1;
                                auto const memset_size = address_diff(next, memset_dest);
                                DENSITY_ASSUME_ALIGNED(memset_dest, alignof(uintptr_t));
                                DENSITY_ASSUME_UINT_ALIGNED(memset_size, alignof(uintptr_t));
                                std::memset(memset_dest, 0, memset_size);
                            }
                        }
                        else
                        {
                            /* The member m_next is zeroed even if s_deallocate_zeroed_pages is false, and before
                                deallocating the page, so that a producer that is late in the page switch, and that
                                has pinned this page, does not find a pointer to a page that may have been recycled.
                                The consumers instead rely on m_head (see move_next).
                                After the zeroing the producers can't reach the next page from this one. */
                            m_queue->Base::complete_page_switch(m_control, next);

                            raw_atomic_store(&m_control->m_next, uintptr_t(0), mem_release);

                            if (Base::s_deallocate_zeroed_pages)
                                m_queue->ALLOCATOR_TYPE::deallocate_page_zeroed(m_control);
                            else
                                m_queue->ALLOCATOR_TYPE::deallocate_page(m_control);
                        }
                        return true;
                    }
                    else
                    {
                        return false;
                    }
                }

                /** Reads m_head. If it is still nullptr, tries to set it to the first page (if any) */
                static ControlBlock * init_head(LFQueue_Head * i_queue) noexcept
                {
                    // control and next are both null - initialize the head
                    auto head = i_queue->m_head.load();
                    if (head == nullptr)
                    {
                        auto const initial_page = i_queue->Base::get_initial_page();

                        /* If this CAS succeeds, we have to update our local variable head. Otherwise
                            after the call we have the value of m_head stored by another concurrent consumer. */
                        if (i_queue->m_head.compare_exchange_strong(head, initial_page))
                            head = initial_page;
                    }

                    DENSITY_ASSUME_ALIGNED(head, Base::s_alloc_granularity);
                    return head;
                }

            }; // Consume

          private: // data members
            alignas(destructive_interference_size) std::atomic<ControlBlock *> m_head{nullptr};
        };

    } // namespace detail

} // namespace density
