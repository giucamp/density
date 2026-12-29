//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2026.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

#include "../test_framework/density_test_common.h"

//

#include "../test_framework/progress.h"
#include <cstddef>
#include <cstdint>
#include <density/conc_heter_queue.h>
#include <density/default_allocator.h>
#include <density/detail/singleton_ptr.h>
#include <density/heter_queue.h>
#include <density/lf_heter_queue.h>
#include <density/sp_heter_queue.h>
#include <iterator>
#include <new>
#include <ostream>

/* Tests for the bugs 14 and 15 described in doc/thread_safety_fixes.md, and for some of the smaller fixes. They don't need more
    than one thread, and they are the same for all the queues. */
namespace density_tests
{
    namespace
    {
        /** Allocator that refuses the huge blocks and alignments, because with the sanitizers the operator new terminates the program */
        class LimitedAllocator : public density::default_allocator
        {
            static constexpr size_t s_max_size = 1 << 26;

          public:
            void * allocate(size_t i_size, size_t i_alignment, size_t i_alignment_offset = 0)
            {
                if (i_size > s_max_size || i_alignment > s_max_size)
                    throw std::bad_alloc();
                return density::default_allocator::allocate(
                  i_size, i_alignment, i_alignment_offset);
            }

            void * try_allocate(
              size_t i_size, size_t i_alignment, size_t i_alignment_offset = 0) noexcept
            {
                if (i_size > s_max_size || i_alignment > s_max_size)
                    return nullptr;
                return density::default_allocator::try_allocate(
                  i_size, i_alignment, i_alignment_offset);
            }
        };

        template <typename QUEUE> struct NonReentrantApi
        {
            using Queue   = QUEUE;
            using Consume = typename QUEUE::consume_operation;
            static Consume start(QUEUE & i_queue) { return i_queue.try_start_consume(); }
        };

        template <typename QUEUE> struct ReentrantApi
        {
            using Queue   = QUEUE;
            using Consume = typename QUEUE::reentrant_consume_operation;
            static Consume start(QUEUE & i_queue) { return i_queue.try_start_reentrant_consume(); }
        };

        template <typename API> void check_and_commit(typename API::Queue & i_queue, int i_expected)
        {
            auto consume = API::start(i_queue);
            DENSITY_TEST_ASSERT(consume && consume.template element<int>() == i_expected);
            consume.commit();
        }

        /** Assigning a consume to another one that is not empty must cancel the latter. heter_queue committed it, so the
            element was lost. */
        template <typename API> void consume_move_assign_test()
        {
            using Queue   = typename API::Queue;
            using Consume = typename API::Consume;

            Queue queue;
            queue.push(1);
            queue.push(2);

            auto consume = API::start(queue);
            DENSITY_TEST_ASSERT(consume.template element<int>() == 1);
            consume = Consume();
            DENSITY_TEST_ASSERT(consume.empty());
            check_and_commit<API>(queue, 1);

            // the source is bound to an operation on another queue
            Queue other_queue;
            other_queue.push(3);
            consume = API::start(queue);
            consume = API::start(other_queue);
            DENSITY_TEST_ASSERT(consume && consume.template element<int>() == 3);
            consume.commit();
            check_and_commit<API>(queue, 2); // if the mutex was still locked, this would be a deadlock
            DENSITY_TEST_ASSERT(queue.empty() && other_queue.empty());

            // the target is empty, but it has been used
            queue.push(4);
            consume = API::start(queue);
            consume.commit();
            check_and_commit<API>((queue.push(5), queue), 5);

            // self assignment
            queue.push(6);
            consume     = API::start(queue);
            auto & same = consume;
            consume     = std::move(same);
            DENSITY_TEST_ASSERT(consume && consume.template element<int>() == 6);
            consume.commit();
            DENSITY_TEST_ASSERT(queue.empty());
        }

        /** In a reentrant consume the source may be bound to another element of the same queue */
        template <typename QUEUE> void reentrant_consume_same_queue_test()
        {
            using Api = ReentrantApi<QUEUE>;
            QUEUE queue;
            queue.push(1);
            queue.push(2);
            auto consume = Api::start(queue);
            consume      = Api::start(queue);
            DENSITY_TEST_ASSERT(consume && consume.template element<int>() == 2);
            check_and_commit<Api>(queue, 1);
            consume.commit();
            DENSITY_TEST_ASSERT(queue.empty());
        }

        /** An empty operation must not return a queue, even if it has been used before */
        template <typename CONSUME, typename QUEUE> void consume_queue_test(CONSUME i_consume, QUEUE & i_queue)
        {
            DENSITY_TEST_ASSERT(CONSUME().queue() == nullptr);
            DENSITY_TEST_ASSERT(i_consume.queue() == &i_queue);
            CONSUME moved(std::move(i_consume));
            DENSITY_TEST_ASSERT(moved.queue() == &i_queue);
            moved.cancel();
            DENSITY_TEST_ASSERT(moved.queue() == nullptr);
        }

        /** Random access iterator that generates the elements, so that a range can be longer than the memory */
        class Generator
        {
          public:
            using iterator_category = std::random_access_iterator_tag;
            using value_type        = double;
            using difference_type   = std::ptrdiff_t;
            using pointer           = const double *;
            using reference         = double;

            explicit Generator(std::ptrdiff_t i_index) noexcept : m_index(i_index) {}
            double      operator*() const noexcept { return static_cast<double>(m_index); }
            Generator & operator++() noexcept
            {
                m_index++;
                return *this;
            }
            friend bool operator==(const Generator & i_first, const Generator & i_second) noexcept
            {
                return i_first.m_index == i_second.m_index;
            }
            friend bool operator!=(const Generator & i_first, const Generator & i_second) noexcept
            {
                return !(i_first == i_second);
            }
            friend std::ptrdiff_t
              operator-(const Generator & i_first, const Generator & i_second) noexcept
            {
                return i_first.m_index - i_second.m_index;
            }

          private:
            std::ptrdiff_t m_index;
        };

        template <typename FUNCTION> bool throws_bad_alloc(const FUNCTION & i_function)
        {
            try
            {
                i_function();
            }
            catch (const std::bad_alloc &)
            {
                return true;
            }
            return false;
        }

        /** Raw blocks so big that the computation of the address or of the size overflows. heter_queue returned the address of a
            block that seemed to fit in the page. */
        template <typename PUT> void huge_raw_block_test(PUT i_put)
        {
            constexpr size_t max_size = static_cast<size_t>(-1);

            // sizeof(double) * element_count overflows, and the result would be 8 bytes
            constexpr auto element_count =
              static_cast<std::ptrdiff_t>(max_size / sizeof(double) + 1 + 1);
            DENSITY_TEST_ASSERT(throws_bad_alloc(
              [&] { i_put.raw_allocate_copy(Generator(0), Generator(element_count)); }));

            for (size_t const alignment : {1, 4, 8, 64})
                for (size_t const distance : {64, 4096, 65536, 1 << 20})
                    DENSITY_TEST_ASSERT(throws_bad_alloc(
                      [&] { i_put.raw_allocate(max_size - distance + 1, alignment); }));
            DENSITY_TEST_ASSERT(throws_bad_alloc([&] { i_put.raw_allocate(max_size, 1); }));

            // the transaction can still be used
            auto const values = i_put.raw_allocate_copy(Generator(0), Generator(100));
            for (int i = 0; i < 100; i++)
                DENSITY_TEST_ASSERT(values[i] == i);
            i_put.commit();
        }

        /** Alignments so big that aligning an address may wrap it to zero, if the pointers have 32 bits */
        template <typename PUT> void huge_alignment_test(PUT i_put)
        {
            for (size_t alignment = static_cast<size_t>(-1) / 16 + 1; alignment != 0; alignment *= 2)
            {
                void * block = nullptr;
                bool const failed =
                  throws_bad_alloc([&] { block = i_put.raw_allocate(0, alignment); });
                DENSITY_TEST_ASSERT(
                  failed || (block != nullptr && density::address_is_aligned(block, alignment)));
            }
            i_put.commit();
        }

        /** Like huge_raw_block_test, for the functions that return null */
        template <typename PUT> void huge_raw_block_try_test(PUT i_put)
        {
            constexpr size_t max_size = static_cast<size_t>(-1);
            constexpr auto   element_count =
              static_cast<std::ptrdiff_t>(max_size / sizeof(double) + 1 + 1);
            for (auto const guarantee : {density::progress_wait_free,
                                         density::progress_lock_free,
                                         density::progress_obstruction_free,
                                         density::progress_blocking})
            {
                DENSITY_TEST_ASSERT(
                  i_put.try_raw_allocate_copy(guarantee, Generator(0), Generator(element_count)) ==
                  nullptr);
                DENSITY_TEST_ASSERT(i_put.try_raw_allocate(guarantee, max_size, 1) == nullptr);
                DENSITY_TEST_ASSERT(
                  i_put.try_raw_allocate(guarantee, max_size - 4096 + 1, 8) == nullptr);
            }
            i_put.commit();
        }

        template <typename QUEUE> void common_tests()
        {
            consume_move_assign_test<NonReentrantApi<QUEUE>>();
            consume_move_assign_test<ReentrantApi<QUEUE>>();
            reentrant_consume_same_queue_test<QUEUE>();

            QUEUE queue;
            queue.push(1);
            consume_queue_test(queue.try_start_reentrant_consume(), queue);

            huge_raw_block_test(queue.start_push(2));
            huge_raw_block_test(queue.start_reentrant_push(3));
            huge_alignment_test(queue.start_push(4));
            huge_alignment_test(queue.start_reentrant_push(5));
            for (int i = 1; i <= 5; i++)
                check_and_commit<NonReentrantApi<QUEUE>>(queue, i);
        }

        template <typename QUEUE> void try_put_tests()
        {
            QUEUE queue;
            queue.push(1);
            consume_queue_test(queue.try_start_consume(), queue);
            huge_raw_block_try_test(queue.start_push(2));
            huge_raw_block_try_test(queue.start_reentrant_push(3));
        }

        /** detail::SingletonPtr::get returned an object instead of a pointer, so it could not be compiled */
        void singleton_test()
        {
            struct Singleton
            {
                int m_value = 42;
            };
            density::detail::SingletonPtr<Singleton> const singleton;
            DENSITY_TEST_ASSERT(singleton.get() == &*singleton && singleton.get()->m_value == 42);
        }

        void size_functions_test()
        {
            using namespace density::detail;
            constexpr size_t max_size = static_cast<size_t>(-1);
            DENSITY_TEST_ASSERT(array_size(0, 8) == 0 && array_size(3, 8) == 24);
            DENSITY_TEST_ASSERT(array_size(max_size / 8, 8) == max_size - 7);
            DENSITY_TEST_ASSERT(array_size(max_size / 8 + 1, 8) == max_size - 7);
            DENSITY_TEST_ASSERT(array_size(max_size, 1) == max_size);
            DENSITY_TEST_ASSERT(size_upper_align(0, 8) == 0 && size_upper_align(1, 8) == 8);
            DENSITY_TEST_ASSERT(size_upper_align(8, 8) == 8 && size_upper_align(9, 8) == 16);
            DENSITY_TEST_ASSERT(size_upper_align(max_size - 7, 8) == max_size - 7);
            DENSITY_TEST_ASSERT(size_upper_align(max_size - 6, 8) == max_size - 7);
            DENSITY_TEST_ASSERT(size_upper_align(max_size, 1) == max_size);
        }
    } // namespace

    void common_queue_regression_tests(std::ostream & i_ostream)
    {
        PrintScopeDuration dur(i_ostream, "common queue regression tests");

        using Type = density::runtime_type<>;

        size_functions_test();
        singleton_test();

        common_tests<density::heter_queue<Type, LimitedAllocator>>();
        common_tests<density::conc_heter_queue<Type, LimitedAllocator>>();
        common_tests<density::lf_heter_queue<Type, LimitedAllocator>>();
        common_tests<density::sp_heter_queue<Type, LimitedAllocator>>();
        try_put_tests<density::lf_heter_queue<Type, LimitedAllocator>>();
        try_put_tests<density::sp_heter_queue<Type, LimitedAllocator>>();
    }

} // namespace density_tests
