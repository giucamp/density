//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2026.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

#include "../test_framework/density_test_common.h"

//

#include "../test_framework/progress.h"
#include "../test_framework/test_allocators.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <density/lf_heter_queue.h>
#include <density/sp_heter_queue.h>
#include <functional>
#include <limits>
#include <new>
#include <ostream>
#include <thread>
#include <vector>

/* Tests for the bugs described in doc/thread_safety_fixes.md, from the bug 7 on. */
namespace density_tests
{
    namespace
    {
        /** Allocator that:
            - checks that the zeroed pages are really zeroed
            - counts the pages allocated and not deallocated, separately for zeroed and non-zeroed pages
            - calls t_on_pin, if any, after a page has been pinned by the current thread
            - calls t_on_unpin, if any, after a page has been unpinned by the current thread
            - refuses the huge blocks */
        template <size_t PAGE_CAPACITY_AND_ALIGNMENT>
        class RegressionAllocator
            : public density::basic_default_allocator<PAGE_CAPACITY_AND_ALIGNMENT>
        {
            using Base = density::basic_default_allocator<PAGE_CAPACITY_AND_ALIGNMENT>;

          public:
            static std::atomic<int64_t>                       s_pages, s_zeroed_pages;
            static thread_local std::function<void(void *)> * t_on_pin;
            static thread_local std::function<void(void *)> * t_on_unpin;

            /* Huge sizes are refused here, because the sanitizers abort the program if they get to operator new */
            void * allocate(size_t i_size, size_t i_alignment, size_t i_alignment_offset = 0)
            {
                if (i_size > (std::numeric_limits<size_t>::max)() / 2)
                    throw std::bad_alloc();
                return Base::allocate(i_size, i_alignment, i_alignment_offset);
            }

            void * try_allocate(
              size_t i_size, size_t i_alignment, size_t i_alignment_offset = 0) noexcept
            {
                if (i_size > (std::numeric_limits<size_t>::max)() / 2)
                    return nullptr;
                return Base::try_allocate(i_size, i_alignment, i_alignment_offset);
            }

            void * allocate_page()
            {
                auto const page = Base::allocate_page();
                s_pages.fetch_add(1);
                return page;
            }

            void * try_allocate_page(density::progress_guarantee i_progress_guarantee) noexcept
            {
                auto const page = Base::try_allocate_page(i_progress_guarantee);
                if (page != nullptr)
                    s_pages.fetch_add(1);
                return page;
            }

            void deallocate_page(void * i_page) noexcept
            {
                s_pages.fetch_sub(1);
                Base::deallocate_page(i_page);
            }

            void * allocate_page_zeroed()
            {
                auto const page = Base::allocate_page_zeroed();
                DENSITY_TEST_ASSERT(mem_equal(page, Base::page_size, 0));
                s_zeroed_pages.fetch_add(1);
                return page;
            }

            void * try_allocate_page_zeroed(density::progress_guarantee i_progress_guarantee) noexcept
            {
                auto const page = Base::try_allocate_page_zeroed(i_progress_guarantee);
                if (page != nullptr)
                {
                    DENSITY_TEST_ASSERT(mem_equal(page, Base::page_size, 0));
                    s_zeroed_pages.fetch_add(1);
                }
                return page;
            }

            void deallocate_page_zeroed(void * i_page) noexcept
            {
                s_zeroed_pages.fetch_sub(1);
                Base::deallocate_page_zeroed(i_page);
            }

            void pin_page(void * i_address) noexcept
            {
                Base::pin_page(i_address);
                if (t_on_pin != nullptr)
                    (*t_on_pin)(i_address);
            }

            void unpin_page(void * i_address) noexcept
            {
                Base::unpin_page(i_address);
                if (t_on_unpin != nullptr)
                    (*t_on_unpin)(i_address);
            }

            void unpin_page(
              density::progress_guarantee i_progress_guarantee, void * i_address) noexcept
            {
                Base::unpin_page(i_progress_guarantee, i_address);
            }
        };

        template <size_t PAGE> std::atomic<int64_t> RegressionAllocator<PAGE>::s_pages{0};
        template <size_t PAGE> std::atomic<int64_t> RegressionAllocator<PAGE>::s_zeroed_pages{0};
        template <size_t PAGE>
        thread_local std::function<void(void *)> * RegressionAllocator<PAGE>::t_on_pin = nullptr;
        template <size_t PAGE>
        thread_local std::function<void(void *)> * RegressionAllocator<PAGE>::t_on_unpin = nullptr;

        constexpr size_t test_page_size = 1024;

        using TestAllocator      = RegressionAllocator<test_page_size>;
        using SmallPageAllocator = RegressionAllocator<256>;

        void * page_of(void * i_address)
        {
            return density::address_lower_align(i_address, test_page_size);
        }

        /** Every page must return to the pool it comes from, otherwise it is never reused. */
        template <typename ALLOCATOR = TestAllocator> void check_page_balance()
        {
            DENSITY_TEST_ASSERT(ALLOCATOR::s_pages.load() == 0);
            DENSITY_TEST_ASSERT(ALLOCATOR::s_zeroed_pages.load() == 0);
        }

        /** Many producers on an almost empty queue: they often help each other while the blocks get
            consumed. Every thread does a put before each consume, so the consume can't fail. */
        template <typename QUEUE> void put_consume_test()
        {
            {
                QUEUE                    queue;
                std::vector<std::thread> threads;
                std::atomic<uint64_t>    sum{0};
                uint64_t const           thread_count = 8, puts_per_thread = 20000;
                for (uint64_t thread_index = 0; thread_index < thread_count; thread_index++)
                {
                    threads.emplace_back([&, thread_index] {
                        for (uint64_t i = 0; i < puts_per_thread; i++)
                        {
                            queue.push(thread_index * puts_per_thread + i);
                            auto consume = queue.try_start_consume();
                            DENSITY_TEST_ASSERT(consume || !QUEUE::is_seq_cst);
                            if (consume)
                            {
                                sum.fetch_add(consume.template element<uint64_t>());
                                consume.commit();
                            }
                        }
                    });
                }
                for (auto & thread : threads)
                    thread.join();

                while (auto consume = queue.try_start_consume())
                {
                    sum.fetch_add(consume.template element<uint64_t>());
                    consume.commit();
                }
                uint64_t const count = thread_count * puts_per_thread;
                DENSITY_TEST_ASSERT(sum.load() == count * (count - 1) / 2);
            }
            check_page_balance();
        }

        /** The queue always contains a committed element, so empty() must return false, even if meanwhile
            the head returns to the address it had when empty() has started. */
        template <typename QUEUE> void recycled_head_page_test()
        {
            {
                QUEUE        queue;
                auto         first_put = queue.start_push(1);
                void * const first     = first_put.element_ptr();

                // put (and cancel) until the first page is full, then put an element in the second page
                while (page_of(queue.start_push(1).element_ptr()) == page_of(first))
                {
                }
                queue.push(1);

                bool                        fired = false;
                std::function<void(void *)> on_unpin([&](void * i_page) {
                    if (fired || page_of(i_page) != page_of(first))
                        return;
                    fired = true;
                    std::thread([&] {
                        first_put.commit();
                        queue.try_pop();
                        for (bool same_address = false; !same_address;)
                        {
                            auto put     = queue.start_push(1);
                            same_address = put.element_ptr() == first;
                            put.commit();
                            queue.try_pop(); // removes the previous element, not this one
                        }
                    }).join();
                });
                TestAllocator::t_on_unpin = &on_unpin;
                bool const is_empty       = queue.empty();
                TestAllocator::t_on_unpin = nullptr;
                DENSITY_TEST_ASSERT(fired && !is_empty);
            }
            check_page_balance();
        }

        /** The consumer skips the element 1, which is still being produced. While the consumer moves to the
            next page, the same producer commits the element 1, and then puts the element 2. The consumer must
            get the element 1. If instead the element 1 is not committed, the consumer must get the element 2. */
        template <typename QUEUE> void skipped_put_test(bool i_commit_first)
        {
            {
                QUEUE        queue;
                auto         first_put  = queue.start_push(1);
                void * const first_page = page_of(first_put.element_ptr());

                // put (and cancel) until the first page is full
                while (page_of(queue.start_push(0).element_ptr()) == first_page)
                {
                }

                bool                        fired = false;
                std::function<void(void *)> on_pin([&](void * i_address) {
                    if (fired || page_of(i_address) == first_page)
                        return;
                    fired = true;
                    std::thread([&] {
                        if (i_commit_first)
                            first_put.commit();
                        queue.push(2);
                    }).join();
                });
                TestAllocator::t_on_pin = &on_pin;
                auto consume            = queue.try_start_consume();
                TestAllocator::t_on_pin = nullptr;
                DENSITY_TEST_ASSERT(fired && consume);
                DENSITY_TEST_ASSERT(consume.template element<int>() == (i_commit_first ? 1 : 2));
                consume.commit();

                if (!i_commit_first)
                {
                    DENSITY_TEST_ASSERT(queue.empty() && !queue.try_start_consume());
                    first_put.commit();
                }
                consume = queue.try_start_consume();
                DENSITY_TEST_ASSERT(
                  consume && consume.template element<int>() == (i_commit_first ? 2 : 1));
                consume.commit();
                DENSITY_TEST_ASSERT(queue.empty());
            }
            check_page_balance();
        }

        /** Every producer starts two puts, and then commits them in order: a consumer often finds the second
            element consumable, after having skipped the first. Every consumer must observe the elements of a
            producer in order. The duration is limited, because if the processors are shared with many other
            threads the producers spend most of the time waiting for the consumers. */
        template <typename QUEUE>
        void put_order_test(uint64_t i_producer_count, uint64_t i_consumer_count)
        {
            {
                struct Element
                {
                    uint64_t m_producer, m_index;
                };

                QUEUE                    queue;
                std::vector<std::thread> threads;
                uint64_t const           puts_per_producer = 50000 / i_producer_count * 2;
                std::atomic<uint64_t>    produced{0}, consumed{0}, active_producers{i_producer_count};
                auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
                for (uint64_t producer = 0; producer < i_producer_count; producer++)
                {
                    threads.emplace_back([&, producer] {
                        uint64_t i = 0;
                        for (; i < puts_per_producer && std::chrono::steady_clock::now() < deadline; i += 2)
                        {
                            // limit the size of the queue, so that the consumers are often near to the tail
                            while (i * i_producer_count > consumed.load() + 64)
                                std::this_thread::yield();
                            auto first  = queue.start_push(Element{producer, i});
                            auto second = queue.start_push(Element{producer, i + 1});
                            first.commit();
                            second.commit();
                        }
                        produced.fetch_add(i);
                        active_producers.fetch_sub(1);
                    });
                }
                for (uint64_t consumer = 0; consumer < i_consumer_count; consumer++)
                {
                    threads.emplace_back([&] {
                        std::vector<uint64_t> next_index(i_producer_count, 0);
                        while (active_producers.load() > 0 || consumed.load() < produced.load())
                        {
                            if (auto consume = queue.try_start_consume())
                            {
                                auto const element = consume.template element<Element>();
                                DENSITY_TEST_ASSERT(element.m_producer < i_producer_count);
                                auto & next = next_index[static_cast<size_t>(element.m_producer)];
                                DENSITY_TEST_ASSERT(element.m_index >= next);
                                next = element.m_index + 1;
                                consume.commit();
                                consumed.fetch_add(1);
                            }
                        }
                    });
                }
                for (auto & thread : threads)
                    thread.join();
                DENSITY_TEST_ASSERT(queue.empty());
            }
            check_page_balance();
        }

        /** Many threads on some queues that exchange their pages. The pages are small, so that they are
            continuously retired and recycled. A consumer must never get an element of another queue.
            Note: the bug 12 is a matter of a few instructions, so this test detects it often in the builds with
            the thread sanitizer, and rarely in the others. */
        template <typename QUEUE> void shared_pages_test()
        {
            {
                struct Element
                {
                    size_t   m_queue;
                    uint64_t m_value;
                };

                constexpr size_t      queue_count = 4;
                QUEUE                 queues[queue_count];
                std::atomic<uint64_t> sums[queue_count];
                for (auto & sum : sums)
                    sum.store(0);

                auto const try_consume = [&](size_t i_queue) {
                    auto consume = queues[i_queue].try_start_consume();
                    if (!consume)
                        return false;
                    auto const element = consume.template element<Element>();
                    DENSITY_TEST_ASSERT(element.m_queue == i_queue);
                    sums[i_queue].fetch_sub(element.m_value);
                    consume.commit();
                    return true;
                };

                std::vector<std::thread> threads;
                for (uint64_t thread_index = 0; thread_index < 64; thread_index++)
                {
                    threads.emplace_back([&, thread_index] {
                        for (uint64_t i = 0; i < 4000; i++)
                        {
                            size_t const target = static_cast<size_t>((i * 7 + thread_index) % queue_count);
                            sums[target].fetch_add(i + 1);
                            queues[target].push(Element{target, i + 1});
                            try_consume(static_cast<size_t>((i * 5 + thread_index) % queue_count));
                        }
                    });
                }
                for (auto & thread : threads)
                    thread.join();

                for (size_t i = 0; i < queue_count; i++)
                {
                    while (try_consume(i))
                    {
                    }
                    DENSITY_TEST_ASSERT(sums[i].load() == 0);
                }
            }
            check_page_balance<SmallPageAllocator>();
        }

        /** These sizes overflow the computation of the size of the block */
        template <typename QUEUE> void huge_raw_block_test()
        {
            {
                QUEUE queue;
                auto  put = queue.start_push(1);
                for (size_t const alignment : {size_t(1), size_t(8), size_t(64)})
                {
                    size_t const size = (std::numeric_limits<size_t>::max)() - (alignment - 1);

                    bool bad_alloc = false;
                    try
                    {
                        put.raw_allocate(size, alignment);
                    }
                    catch (const std::bad_alloc &)
                    {
                        bad_alloc = true;
                    }
                    DENSITY_TEST_ASSERT(bad_alloc);
                    DENSITY_TEST_ASSERT(
                      put.try_raw_allocate(density::progress_blocking, size, alignment) == nullptr);
                    DENSITY_TEST_ASSERT(
                      put.try_raw_allocate(density::progress_lock_free, size, alignment) == nullptr);
                }
                put.commit();
                DENSITY_TEST_ASSERT(queue.try_pop() && queue.empty());
            }
            check_page_balance();
        }

        template <typename QUEUE> void empty_consume_test()
        {
            QUEUE queue;
            queue.push(1);

            auto consume = queue.try_start_consume();
            DENSITY_TEST_ASSERT(consume.queue() == &queue);
            consume.commit();
            DENSITY_TEST_ASSERT(consume.empty() && consume.queue() == nullptr);

            queue.push(1);
            auto reentrant_consume = queue.try_start_reentrant_consume();
            DENSITY_TEST_ASSERT(reentrant_consume.queue() == &queue);
            reentrant_consume.commit();
            DENSITY_TEST_ASSERT(reentrant_consume.empty() && reentrant_consume.queue() == nullptr);
        }

        template <
          density::concurrency_cardinality PROD_CARDINALITY,
          density::concurrency_cardinality CONSUMER_CARDINALITY,
          density::consistency_model       CONSISTENCY_MODEL,
          typename ALLOCATOR = TestAllocator>
        using TestQueue = density::lf_heter_queue<
          density::runtime_type<>,
          ALLOCATOR,
          PROD_CARDINALITY,
          CONSUMER_CARDINALITY,
          CONSISTENCY_MODEL>;

        template <
          density::concurrency_cardinality PROD_CARDINALITY,
          density::concurrency_cardinality CONSUMER_CARDINALITY,
          typename ALLOCATOR = TestAllocator>
        using SpTestQueue = density::sp_heter_queue<
          density::runtime_type<>,
          ALLOCATOR,
          PROD_CARDINALITY,
          CONSUMER_CARDINALITY>;

        template <typename QUEUE> void any_cardinality_tests()
        {
            huge_raw_block_test<QUEUE>();
            empty_consume_test<QUEUE>();
            check_page_balance();
        }
    } // namespace

    void lf_heter_queue_regression_tests(std::ostream & i_ostream)
    {
        PrintScopeDuration dur(i_ostream, "lock-free heterogeneous queue regression tests");

        constexpr auto mult    = density::concurrency_multiple;
        constexpr auto single  = density::concurrency_single;
        constexpr auto seq_cst = density::consistency_sequential;
        constexpr auto relaxed = density::consistency_relaxed;

        any_cardinality_tests<TestQueue<mult, mult, seq_cst>>();
        any_cardinality_tests<TestQueue<mult, mult, relaxed>>();
        any_cardinality_tests<TestQueue<mult, single, seq_cst>>();
        any_cardinality_tests<TestQueue<mult, single, relaxed>>();
        any_cardinality_tests<TestQueue<single, mult, seq_cst>>();
        any_cardinality_tests<TestQueue<single, single, seq_cst>>();

        recycled_head_page_test<TestQueue<mult, mult, seq_cst>>();
        recycled_head_page_test<TestQueue<mult, mult, relaxed>>();
        recycled_head_page_test<TestQueue<single, mult, seq_cst>>();

        for (bool const commit_first : {false, true})
        {
            skipped_put_test<TestQueue<mult, mult, seq_cst>>(commit_first);
            skipped_put_test<TestQueue<single, mult, seq_cst>>(commit_first);
            skipped_put_test<SpTestQueue<mult, mult>>(commit_first);
            skipped_put_test<SpTestQueue<single, mult>>(commit_first);
        }

        put_order_test<TestQueue<mult, mult, seq_cst>>(3, 3);
        put_order_test<TestQueue<mult, single, seq_cst>>(3, 1);
        put_order_test<TestQueue<single, mult, seq_cst>>(1, 3);
        put_order_test<TestQueue<single, single, seq_cst>>(1, 1);
        put_order_test<SpTestQueue<mult, mult>>(3, 3);
        put_order_test<SpTestQueue<mult, single>>(3, 1);

        shared_pages_test<TestQueue<mult, mult, seq_cst, SmallPageAllocator>>();
        shared_pages_test<TestQueue<mult, mult, relaxed, SmallPageAllocator>>();
        shared_pages_test<SpTestQueue<mult, mult, SmallPageAllocator>>();

        put_consume_test<TestQueue<mult, mult, seq_cst>>();
        put_consume_test<TestQueue<mult, mult, relaxed>>();
    }

} // namespace density_tests
