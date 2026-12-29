
//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2018.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

#pragma once
#include <cstdint>
#include <density/default_allocator.h>
#include <density/density_common.h>
#include <limits>
#include <new>
#include <type_traits>
#include <utility>

namespace density
{
    /** \cond INTERNAL_DOC */

    namespace detail
    {
        /* Something to do when a lifo_object_stack is rewound: the destruction of an object. It is in the stack,
           immediately before the object, so the address of the object is known from the one of the effect.
           The effects are linked from the most recent to the oldest. */
        struct LifoEffect
        {
            LifoEffect * m_prev;
            void (*m_run)(LifoEffect * i_effect); // never throws

            LifoEffect(LifoEffect * i_prev, void (*i_run)(LifoEffect *)) noexcept
                : m_prev(i_prev), m_run(i_run)
            {
            }
        };

        /* The effect of an array: one for all the elements */
        struct LifoArrayEffect : LifoEffect
        {
            size_t m_count;

            LifoArrayEffect(
              LifoEffect * i_prev, void (*i_run)(LifoEffect *), size_t i_count) noexcept
                : LifoEffect(i_prev, i_run), m_count(i_count)
            {
            }
        };

        /* The object that lifo_object_stack::defer puts on the stack */
        template <typename FUNCTION> class LifoDeferredCall
        {
          public:
            template <typename SOURCE>
            explicit LifoDeferredCall(SOURCE && i_source)
                : m_function(std::forward<SOURCE>(i_source))
            {
            }

            LifoDeferredCall(const LifoDeferredCall &) = delete;
            LifoDeferredCall & operator=(const LifoDeferredCall &) = delete;

            ~LifoDeferredCall() { m_function(); }

          private:
            FUNCTION m_function;
        };

        /* Destroys the elements of an array constructed so far, in case of exception */
        template <typename TYPE> class LifoArrayBuilder
        {
          public:
            explicit LifoArrayBuilder(TYPE * i_elements) noexcept : m_elements(i_elements) {}

            LifoArrayBuilder(const LifoArrayBuilder &) = delete;
            LifoArrayBuilder & operator=(const LifoArrayBuilder &) = delete;

            ~LifoArrayBuilder() { destroy(m_elements, m_count); }

            /* Constructs all the elements. TYPE() would initialize also the trivial types. */
            void construct(size_t i_count)
            {
                default_construct(i_count, std::is_trivial<TYPE>());
                m_count = 0;
            }

            /* The parameters are used for all the elements, so they can't be forwarded */
            template <typename... CONSTRUCTION_PARAMS>
            void construct(size_t i_count, CONSTRUCTION_PARAMS &... i_construction_params)
            {
                for (; m_count < i_count; m_count++)
                    ::new (next_element()) TYPE(i_construction_params...);
                m_count = 0; // now they are not of the builder any more
            }

            /* Destroys the elements from the last to the first */
            static void destroy(TYPE * i_elements, size_t i_count) noexcept
            {
                for (; i_count > 0; i_count--)
                    i_elements[i_count - 1].~TYPE();
                (void)i_elements; // MSVC says that it is unused, if the destructor is trivial
            }

          private:
            void default_construct(size_t, std::true_type) noexcept {}

            void default_construct(size_t i_count, std::false_type)
            {
                for (; m_count < i_count; m_count++)
                    ::new (next_element()) TYPE;
            }

            /* Address of the first element not yet constructed. TYPE may be const. */
            void * next_element() const noexcept
            {
                return const_cast<void *>(static_cast<const volatile void *>(m_elements + m_count));
            }

          private:
            TYPE * const m_elements;
            size_t       m_count = 0;
        };

    } // namespace detail

    /** \endcond */

    template <typename UNDERLYING_ALLOCATOR> class lifo_frame;

    /** Stack of heterogeneous objects, that are destroyed all together when the stack is rewound.

        @tparam UNDERLYING_ALLOCATOR Underlying allocator class, that can be stateless or stateful. It must meet the requirements
            of both \ref UntypedAllocator_requirements "UntypedAllocator" and \ref PagedAllocator_requirements "PagedAllocator".

        Like lifo_allocator, a lifo_object_stack gets memory pages from the underlying allocator, and allocating is most times just
        adding a size to a pointer. Unlike lifo_allocator there is no function to deallocate a single block: the user takes a
        \ref mark of the current state of the stack, and later \ref rewind "rewinds" the stack to it. Rewinding destroys all the
        objects created after the mark, from the last to the first, and then deallocates all their memory. So the user has not to know what
        is on the stack, and has nothing to do for each object.

        The class lifo_frame does this in its constructor and in its destructor, and it is the recommended way of using a stack:

        \snippet lifo_examples.cpp lifo_object_stack example 1

        What can be put on the stack:
            - objects of any type, with \ref emplace and \ref emplace_with. Objects with different types and alignments can be mixed.
            - arrays of objects whose size is known at runtime, with \ref emplace_array
            - a function to be called when the stack is rewound, with \ref defer
            - raw memory blocks, with \ref allocate

        <b>Order of the destruction</b>\n
        Rewinding has two steps:
            -# the objects are destroyed and the deferred functions are called, in the reverse order in which they were put on the stack. The
                elements of an array are destroyed in reverse positional order.
            -# the memory is deallocated

        This has some consequences:
            - during the first step all the memory is still allocated: a destructor (or a deferred function) can access any object which is
                older, and any raw memory block or trivially destructible object, even if more recent.
            - an object is on the stack when its constructor has finished. If the constructor puts other objects on the same stack, they
                are older than it, and they are still alive when its destructor is executed. An array is like a single object: all its elements are
                destroyed before anything that their constructors have put on the stack.
            - destructors and deferred functions can use the stack. What they leave on it is destroyed by the same rewind.

        <b>Exceptions</b>\n
        If the construction of an object or of an array throws, the stack is rewound to the state it had before, including anything that
        the constructor has put on it. Destructors and deferred functions must not throw: a type whose destructor
        is not <code>noexcept</code> is a compile time error, and an exception that escapes from a deferred function terminates the program.

        A lifo_object_stack is not thread-safe: it should be used by one thread, or externally synchronized. It is uncopyable and unmovable.
        It is unrelated to the data stack, that is the one used by lifo_array and lifo_buffer: they can be used together with no constraint
        between them.

        The constructor of lifo_object_stack is constexpr and guarantees constant initialization.

        If the address sanitizer is enabled, accessing the memory of an object after the rewind that has destroyed it is reported as an error
        (see DENSITY_POISON_MEMORY).

        Implementation notes
        --------------------------
        An object whose destructor is not trivial is preceded by a record with two pointers: the previous record, and
        the function that calls the destructor. An array has a single record, with the number of the elements too. Trivially destructible objects have
        no record, so they cost what a block of lifo_allocator costs, and rewinding does nothing for them.
        Blocks that are very large according to some implementation-defined criteria are handled with legacy heap allocations.
        When a page is no more used it is immediately deallocated, with the exception of the last one, which is
        deallocated by the destructor of the stack. */
    template <typename UNDERLYING_ALLOCATOR = default_allocator>
    class lifo_object_stack : private UNDERLYING_ALLOCATOR
    {
        /* Header of a memory page, or of an external block, that is a block too large to be in a page.
           They are in a single list, from the most recent to the oldest. */
        struct Chunk
        {
            Chunk * m_prev;
            size_t  m_size; /* size of the external block, or zero if this is a page */
            size_t  m_alignment; /* alignment of the external block */
        };

        static_assert(
          UNDERLYING_ALLOCATOR::page_size / 2 > sizeof(Chunk), "page_size is too small");

        static_assert(
          UNDERLYING_ALLOCATOR::page_alignment >= alignof(Chunk),
          "The alignment of the pages is too small");

      public:
        /** Alias for the template argument UNDERLYING_ALLOCATOR */
        using underlying_allocator = UNDERLYING_ALLOCATOR;

        /** State of a lifo_object_stack, to which the stack can be rewound. It is a small copyable object, and it has no effect by itself. */
        class mark
        {
          private:
            friend lifo_object_stack;

            constexpr mark(
              uintptr_t            i_top,
              uintptr_t            i_end,
              Chunk *              i_last_chunk,
              detail::LifoEffect * i_last_effect) noexcept
                : m_top(i_top), m_end(i_end), m_last_chunk(i_last_chunk),
                  m_last_effect(i_last_effect)
            {
            }

            uintptr_t            m_top;
            uintptr_t            m_end;
            Chunk *              m_last_chunk;
            detail::LifoEffect * m_last_effect;
        };

        /** Default constructor, non-throwing and suitable for constant initialization. */
        constexpr lifo_object_stack() noexcept {}

        /** Constructs passing the underlying allocator as l-value */
        explicit lifo_object_stack(const UNDERLYING_ALLOCATOR & i_underlying_allocator)
            : UNDERLYING_ALLOCATOR(i_underlying_allocator)
        {
        }

        /** Constructs passing the underlying allocator as r-value */
        explicit lifo_object_stack(UNDERLYING_ALLOCATOR && i_underlying_allocator)
            : UNDERLYING_ALLOCATOR(std::move(i_underlying_allocator))
        {
        }

        /** Copy construction not allowed */
        lifo_object_stack(const lifo_object_stack &) = delete;

        /** Copy assignment not allowed */
        lifo_object_stack & operator=(const lifo_object_stack &) = delete;

        /** Rewinds the whole stack, and then deallocates all the memory.

            \pre The behavior is undefined if a lifo_frame of this stack is still alive. */
        ~lifo_object_stack()
        {
            DENSITY_ASSERT(m_innermost_frame == nullptr);

            rewind(mark(s_virgin_top, 0, nullptr, nullptr));

            // rewind may have kept a page
            if (m_last_chunk != nullptr)
            {
                DENSITY_ASSERT_INTERNAL(m_last_chunk->m_prev == nullptr);
                deallocate_page(m_last_chunk);
            }
        }

        /** Allocates a memory block, that is deallocated when the stack is rewound. The content of the block is undefined.
                @param i_size The size of the requested block, in bytes. It can be zero, and it is not required to be a multiple of the alignment.
                @param i_alignment The alignment of the requested block, in bytes.
                @return address of the allocated block, always != nullptr

            \pre The behavior is undefined if either:
                - i_alignment is zero or it is not an integer power of 2

            \n\b Throws: unspecified, or std::bad_alloc if the size or the alignment is too large.
            \n <b>Exception guarantee</b>: strong (in case of exception the function has no observable effects). */
        void * allocate(size_t i_size, size_t i_alignment = alignof(void *))
        {
            return allocate_impl(0, i_size, i_alignment);
        }

        /** Constructs an object on the stack. The object is destroyed when the stack is rewound.
                @tparam TYPE type of the object. The destructor must be <code>noexcept</code>.
                @param i_construction_params parameters forwarded to the constructor. If there are none the object is value-initialized.
                @return a reference to the object

            \b Throws: anything that the constructor throws, and what \ref allocate throws.
            \n <b>Exception guarantee</b>: strong for the stack: it is rewound to the state it had before the call.

            \snippet lifo_examples.cpp lifo_object_stack emplace 1 */
        template <typename TYPE, typename... CONSTRUCTION_PARAMS>
        TYPE & emplace(CONSTRUCTION_PARAMS &&... i_construction_params)
        {
            check_type<TYPE>();
            Transaction transaction(*this);
            auto const  block = allocate_object<TYPE>();
            auto const  object =
              ::new (block) TYPE(std::forward<CONSTRUCTION_PARAMS>(i_construction_params)...);
            add_object<TYPE>(block, std::is_trivially_destructible<TYPE>());
            transaction.commit();
            return *object;
        }

        /** Puts on the stack the object returned by a function. The object is destroyed when the stack is rewound.
                @param i_function callable object to be called without arguments. It must return an object by value.
                @return a reference to the object

            Since C++17 the object is constructed directly on the stack, so its type may be uncopyable and unmovable. With previous
            versions of the standard the type must be at least movable, even if usually the compiler elides the move.

            \b Throws: anything that the function throws, and what \ref allocate throws.
            \n <b>Exception guarantee</b>: strong for the stack: it is rewound to the state it had before the call.

            \snippet lifo_examples.cpp lifo_object_stack emplace_with 1 */
        template <typename FUNCTION>
        auto emplace_with(FUNCTION && i_function) ->
          typename std::remove_reference<decltype(std::forward<FUNCTION>(i_function)())>::type &
        {
            using Type = decltype(std::forward<FUNCTION>(i_function)());
            check_type<Type>();
            Transaction transaction(*this);
            auto const  block  = allocate_object<Type>();
            auto const  object = ::new (block) Type(std::forward<FUNCTION>(i_function)());
            add_object<Type>(block, std::is_trivially_destructible<Type>());
            transaction.commit();
            return *object;
        }

        /** Constructs an array on the stack. The elements are destroyed in reverse positional order when the stack is rewound.
                @tparam TYPE type of the elements. The destructor must be <code>noexcept</code>.
                @param i_count number of elements of the array. It may be zero.
                @param i_construction_params construction parameters to use for every element of the array. They are passed as l-values,
                    even if they are r-values, because they are used many times. If there are none the elements are
                    default-initialized: like for lifo_array, elements with trivial type are not initialized.
                @return a pointer to the first element, always != nullptr

            \b Throws: anything that the constructor throws, and what \ref allocate throws.
            \n <b>Exception guarantee</b>: strong for the stack: the elements already constructed are destroyed, and the
                stack is rewound to the state it had before the call.

            \snippet lifo_examples.cpp lifo_object_stack emplace_array 1 */
        template <typename TYPE, typename... CONSTRUCTION_PARAMS>
        TYPE * emplace_array(size_t i_count, CONSTRUCTION_PARAMS &&... i_construction_params)
        {
            check_type<TYPE>();
            if (i_count > std::numeric_limits<size_t>::max() / sizeof(TYPE))
                throw std::bad_alloc();

            Transaction transaction(*this);
            auto const  block = allocate_impl(
              std::is_trivially_destructible<TYPE>::value ? 0 : sizeof(detail::LifoArrayEffect),
              i_count * sizeof(TYPE),
              object_alignment<TYPE>());
            auto const elements = static_cast<TYPE *>(block);

            // in case of exception the elements are destroyed by the builder, and then the stack is rewound by the transaction
            detail::LifoArrayBuilder<TYPE>(elements).construct(i_count, i_construction_params...);

            add_array<TYPE>(block, i_count, std::is_trivially_destructible<TYPE>());
            transaction.commit();
            return elements;
        }

        /** Puts on the stack a function to be called when the stack is rewound.
                @param i_function callable object to be called without arguments. The returned value is ignored. It is moved or copied on the stack,
                    and destroyed after it is called.

            If an exception is thrown the function is not called.

            \b Throws: anything that copying or moving the function throws, and what \ref allocate throws.
            \n <b>Exception guarantee</b>: strong (in case of exception the call has no observable effects).

            \snippet lifo_examples.cpp lifo_object_stack defer 1 */
        template <typename FUNCTION> void defer(FUNCTION && i_function)
        {
            emplace<detail::LifoDeferredCall<typename std::decay<FUNCTION>::type>>(
              std::forward<FUNCTION>(i_function));
        }

        /** Returns the current state of the stack, that can be passed to \ref rewind.

            \b Throws: nothing. */
        mark get_mark() const noexcept { return mark(m_top, m_end, m_last_chunk, m_last_effect); }

        /** Destroys everything that has been put on the stack since a mark was taken, and then deallocates the memory.
                @param i_mark state of the stack to restore

            After the call the mark is still valid. All the marks taken after it are no more valid.

            \pre The behavior is undefined if either:
                - i_mark was not returned by the member function \ref get_mark of this stack
                - i_mark is no more valid, because the stack has already been rewound to an older mark
                - there is a living lifo_frame of this stack that was constructed after the mark

            \n\b Throws: nothing.

            \snippet lifo_examples.cpp lifo_object_stack rewind 1 */
        void rewind(const mark & i_mark) noexcept
        {
            while (m_last_effect != i_mark.m_last_effect)
            {
                DENSITY_ASSERT(m_last_effect != nullptr); // otherwise the mark is not valid

                /* The effect is removed from the list before it is run: it may put something on this stack, that will be
                    destroyed by the next iterations. The memory is untouched until all the effects have been run. */
                auto const effect = m_last_effect;
                m_last_effect     = effect->m_prev;
                effect->m_run(effect);
            }

            if (DENSITY_LIKELY(m_last_chunk == i_mark.m_last_chunk))
            {
                DENSITY_ASSERT(m_top >= i_mark.m_top && m_end == i_mark.m_end);
                DENSITY_POISON_MEMORY(reinterpret_cast<void *>(i_mark.m_top), m_top - i_mark.m_top);
                m_top = i_mark.m_top;
            }
            else
            {
                deallocate_slow_path(i_mark);
            }
        }

        /** Returns a reference to the underlying allocator */
        UNDERLYING_ALLOCATOR & underlying_allocator_ref() noexcept { return *this; }

        /** Returns a const reference to the underlying allocator */
        const UNDERLYING_ALLOCATOR & underlying_allocator_ref() const noexcept { return *this; }

      private:
        friend class lifo_frame<UNDERLYING_ALLOCATOR>;

        /** \internal Value of m_top when there is no page. With m_end = 0 no block fits, not even an empty one. */
        static constexpr uintptr_t s_virgin_top = 1;

        /** \internal Rewinds the stack when it is destroyed, unless it is committed */
        class Transaction
        {
          public:
            explicit Transaction(lifo_object_stack & i_stack) noexcept
                : m_stack(&i_stack), m_mark(i_stack.get_mark())
            {
            }

            Transaction(const Transaction &) = delete;
            Transaction & operator=(const Transaction &) = delete;

            void commit() noexcept { m_stack = nullptr; }

            ~Transaction()
            {
                if (m_stack != nullptr)
                    m_stack->rewind(m_mark);
            }

          private:
            lifo_object_stack * m_stack;
            mark const          m_mark;
        };

        template <typename TYPE> static void check_type() noexcept
        {
            static_assert(
              std::is_object<TYPE>::value && !std::is_array<TYPE>::value,
              "TYPE must be an object type, and not an array (see emplace_array)");
            static_assert(
              std::is_nothrow_destructible<TYPE>::value, "The destructor of TYPE must be noexcept");
        }

        /** \internal Alignment of the objects of a type: if they have an effect before them, it must be aligned too. */
        template <typename TYPE> static constexpr size_t object_alignment() noexcept
        {
            return std::is_trivially_destructible<TYPE>::value
                     ? alignof(TYPE)
                     : detail::size_max(alignof(TYPE), alignof(detail::LifoArrayEffect));
        }

        /** \internal Allocates the space for an object, and for the effect before it */
        template <typename TYPE> void * allocate_object()
        {
            return allocate_impl(
              std::is_trivially_destructible<TYPE>::value ? 0 : sizeof(detail::LifoEffect),
              sizeof(TYPE),
              object_alignment<TYPE>());
        }

        template <typename TYPE> void add_object(void *, std::true_type) noexcept {}

        /** \internal Adds the effect that destroys an object. The space before it has been allocated by allocate_object. */
        template <typename TYPE> void add_object(void * i_object, std::false_type) noexcept
        {
            auto const effect = address_sub(i_object, sizeof(detail::LifoEffect));
            DENSITY_ASSERT_INTERNAL(address_is_aligned(effect, alignof(detail::LifoEffect)));
            m_last_effect =
              ::new (effect) detail::LifoEffect(m_last_effect, [](detail::LifoEffect * i_effect) {
                  static_cast<TYPE *>(address_add(i_effect, sizeof(detail::LifoEffect)))->~TYPE();
              });
        }

        template <typename TYPE> void add_array(void *, size_t, std::true_type) noexcept {}

        /** \internal Adds the effect that destroys an array. The space before it must be already allocated. */
        template <typename TYPE>
        void add_array(void * i_elements, size_t i_count, std::false_type) noexcept
        {
            auto const effect = address_sub(i_elements, sizeof(detail::LifoArrayEffect));
            DENSITY_ASSERT_INTERNAL(address_is_aligned(effect, alignof(detail::LifoArrayEffect)));
            m_last_effect = ::new (effect) detail::LifoArrayEffect(
              m_last_effect,
              [](detail::LifoEffect * i_effect) {
                  detail::LifoArrayBuilder<TYPE>::destroy(
                    static_cast<TYPE *>(address_add(i_effect, sizeof(detail::LifoArrayEffect))),
                    static_cast<detail::LifoArrayEffect *>(i_effect)->m_count);
              },
              i_count);
        }

        /** \internal Allocates a block, with at least i_prefix_size bytes allocated before it.
            Only the block is aligned: a prefix whose size is a multiple of its alignment is aligned if the block is at least aligned as it. */
        void * allocate_impl(size_t i_prefix_size, size_t i_size, size_t i_alignment)
        {
            DENSITY_ASSERT(i_alignment > 0 && is_power_of_2(i_alignment));

            /* If the pointers have 32 bits, a huge alignment may wrap the address to zero. The check on the alignment is usually
                done by the compiler. */
            auto const block = uint_upper_align(m_top + i_prefix_size, i_alignment);
            if (DENSITY_LIKELY(
                  i_alignment <= UNDERLYING_ALLOCATOR::page_alignment && block <= m_end &&
                  i_size <= m_end - block))
            {
                return set_top(block, i_prefix_size, i_size);
            }
            else
            {
                return allocate_slow_path(i_prefix_size, i_size, i_alignment);
            }
        }

        /** \internal Moves the top to the end of a new block, that is in the current page */
        void * set_top(uintptr_t i_block, size_t i_prefix_size, size_t i_size) noexcept
        {
            DENSITY_ASSERT_INTERNAL(i_block + i_size <= m_end);
            DENSITY_UNPOISON_MEMORY(
              reinterpret_cast<void *>(i_block - i_prefix_size), i_prefix_size + i_size);
            (void)i_prefix_size;
            m_top = i_block + i_size;
            return reinterpret_cast<void *>(i_block);
        }

        DENSITY_NO_INLINE void *
          allocate_slow_path(size_t i_prefix_size, size_t i_size, size_t i_alignment)
        {
            /* With these two conditions the block fits in a new page, wherever the alignment puts it. Note: no sum with
                i_size, that can be any number, so it would overflow. */
            constexpr auto half_page = UNDERLYING_ALLOCATOR::page_size / 2;
            if (
              i_size <= half_page && sizeof(Chunk) + i_prefix_size + (i_alignment - 1) <= half_page)
            {
                push_chunk(UNDERLYING_ALLOCATOR::allocate_page(), 0, 0);
                reset_to_last_page();
                return set_top(
                  uint_upper_align(m_top + i_prefix_size, i_alignment), i_prefix_size, i_size);
            }
            else
            {
                /* External block. The current page is not changed, so the next blocks will continue to fill it. The size and the
                    alignment are limited so that adding the header (and what the underlying allocator adds) does not overflow. */
                constexpr auto max_size = std::numeric_limits<size_t>::max();
                if (i_size > max_size / 2 || i_alignment > max_size / 8)
                    throw std::bad_alloc();
                auto const alignment   = detail::size_max(i_alignment, alignof(Chunk));
                auto const header_size = uint_upper_align(sizeof(Chunk) + i_prefix_size, alignment);
                auto const size        = uint_upper_align(header_size + i_size, alignment);
                auto const chunk       = UNDERLYING_ALLOCATOR::allocate(size, alignment);
                push_chunk(chunk, size, alignment);
                return address_add(chunk, header_size);
            }
        }

        void push_chunk(void * i_chunk, size_t i_size, size_t i_alignment) noexcept
        {
            DENSITY_ASSUME(i_chunk != nullptr);
            DENSITY_ASSERT_INTERNAL(address_is_aligned(i_chunk, alignof(Chunk)));
            auto const chunk   = ::new (i_chunk) Chunk;
            chunk->m_prev      = m_last_chunk;
            chunk->m_size      = i_size;
            chunk->m_alignment = i_alignment;
            m_last_chunk       = chunk;
        }

        /** \internal Makes the last chunk, that must be a page, the current page, empty. */
        void reset_to_last_page() noexcept
        {
            DENSITY_ASSERT_INTERNAL(m_last_chunk->m_size == 0);
            auto const page = reinterpret_cast<uintptr_t>(m_last_chunk);
            m_top           = page + sizeof(Chunk);
            m_end           = page + UNDERLYING_ALLOCATOR::page_size;
            DENSITY_POISON_MEMORY(reinterpret_cast<void *>(m_top), m_end - m_top);
        }

        /** \internal Second part of rewind: deallocates the chunks allocated after the mark, and restores the top. */
        DENSITY_NO_INLINE void deallocate_slow_path(const mark & i_mark) noexcept
        {
            /* If the stack becomes empty one page is not deallocated. Otherwise an empty stack would allocate
                and deallocate a page for every frame. */
            Chunk * page_to_keep = nullptr;
            bool    keep_page    = i_mark.m_last_chunk == nullptr;

            while (m_last_chunk != i_mark.m_last_chunk)
            {
                DENSITY_ASSERT(m_last_chunk != nullptr); // otherwise the mark is not valid

                auto const chunk = m_last_chunk;
                m_last_chunk     = chunk->m_prev;
                if (chunk->m_size != 0)
                {
                    UNDERLYING_ALLOCATOR::deallocate(chunk, chunk->m_size, chunk->m_alignment);
                }
                else if (keep_page)
                {
                    page_to_keep = chunk;
                    keep_page    = false;
                }
                else
                {
                    deallocate_page(chunk);
                }
            }

            if (page_to_keep != nullptr)
            {
                page_to_keep->m_prev = nullptr;
                m_last_chunk         = page_to_keep;
                reset_to_last_page();
            }
            else
            {
                // when the mark was taken there may have been no page, but only external blocks
                if (i_mark.m_end != 0)
                {
                    DENSITY_POISON_MEMORY(
                      reinterpret_cast<void *>(i_mark.m_top), i_mark.m_end - i_mark.m_top);
                }
                m_top = i_mark.m_top;
                m_end = i_mark.m_end;
            }
        }

        void deallocate_page(Chunk * i_page) noexcept
        {
            // the underlying allocator will use this memory
            DENSITY_UNPOISON_MEMORY(i_page, UNDERLYING_ALLOCATOR::page_size);
            UNDERLYING_ALLOCATOR::deallocate_page(i_page);
        }

      private:
        uintptr_t            m_top         = s_virgin_top; /**< address of the first free byte */
        uintptr_t            m_end         = 0; /**< end of the current page */
        Chunk *              m_last_chunk  = nullptr; /**< most recent page or external block */
        detail::LifoEffect * m_last_effect = nullptr; /**< the next to run when rewinding */
        const void * m_innermost_frame = nullptr; /**< used only to detect errors of the user */
    };

    /** Frame of a lifo_object_stack: whatever is put on the stack during the lifetime of a frame is destroyed by the destructor of the frame.

        @tparam UNDERLYING_ALLOCATOR Underlying allocator of the stack.

        \snippet lifo_examples.cpp lifo_object_stack example 1

        Frames can be nested, and a function can receive the frame from the caller to put on it something that must
        survive to the function, while it uses another frame for its temporary objects:

        \snippet lifo_examples.cpp lifo_object_stack example 2

        While a frame is alive only the innermost one can be used, because an object put on an outer frame would be
        destroyed by the inner one. This error is detected with an assert if DENSITY_DEBUG is defined.

        Frames must be destroyed in the reverse order in which they are constructed. This is always true if they are instantiated only in the
        automatic storage (locally in a function or code block).

        lifo_frame is uncopyable and unmovable. */
    template <typename UNDERLYING_ALLOCATOR = default_allocator> class lifo_frame
    {
      public:
        /** Type of the stack */
        using stack_type = lifo_object_stack<UNDERLYING_ALLOCATOR>;

        /** Opens a frame on a stack. The stack must outlive the frame.

            \b Throws: nothing. */
        explicit lifo_frame(stack_type & i_stack) noexcept
            : m_stack(i_stack), m_mark(i_stack.get_mark()), m_outer_frame(i_stack.m_innermost_frame)
        {
            m_stack.m_innermost_frame = this;
        }

        /** Copy construction not allowed */
        lifo_frame(const lifo_frame &) = delete;

        /** Copy assignment not allowed */
        lifo_frame & operator=(const lifo_frame &) = delete;

        /** Destroys everything that has been put on the stack since this frame was constructed, from the last object to the first, and
            then deallocates the memory.

            \pre The behavior is undefined if this is not the innermost frame of the stack. */
        ~lifo_frame()
        {
            DENSITY_ASSERT(is_innermost());
            m_stack.rewind(m_mark);
            m_stack.m_innermost_frame = m_outer_frame;
        }

        /** Allocates a memory block, that is deallocated by the destructor of the frame. See lifo_object_stack::allocate.

            \pre The behavior is undefined if this is not the innermost frame of the stack. */
        void * allocate(size_t i_size, size_t i_alignment = alignof(void *))
        {
            DENSITY_ASSERT(is_innermost());
            return m_stack.allocate(i_size, i_alignment);
        }

        /** Constructs an object, that is destroyed by the destructor of the frame. See lifo_object_stack::emplace.

            \pre The behavior is undefined if this is not the innermost frame of the stack. */
        template <typename TYPE, typename... CONSTRUCTION_PARAMS>
        TYPE & emplace(CONSTRUCTION_PARAMS &&... i_construction_params)
        {
            DENSITY_ASSERT(is_innermost());
            return m_stack.template emplace<TYPE>(
              std::forward<CONSTRUCTION_PARAMS>(i_construction_params)...);
        }

        /** Puts on the stack the object returned by a function. The object is destroyed by the destructor of the frame.
            See lifo_object_stack::emplace_with.

            \pre The behavior is undefined if this is not the innermost frame of the stack. */
        template <typename FUNCTION>
        auto emplace_with(FUNCTION && i_function) ->
          typename std::remove_reference<decltype(std::forward<FUNCTION>(i_function)())>::type &
        {
            DENSITY_ASSERT(is_innermost());
            return m_stack.emplace_with(std::forward<FUNCTION>(i_function));
        }

        /** Constructs an array, whose elements are destroyed by the destructor of the frame. See lifo_object_stack::emplace_array.

            \pre The behavior is undefined if this is not the innermost frame of the stack. */
        template <typename TYPE, typename... CONSTRUCTION_PARAMS>
        TYPE * emplace_array(size_t i_count, CONSTRUCTION_PARAMS &&... i_construction_params)
        {
            DENSITY_ASSERT(is_innermost());
            return m_stack.template emplace_array<TYPE>(
              i_count, std::forward<CONSTRUCTION_PARAMS>(i_construction_params)...);
        }

        /** Puts on the stack a function, that is called by the destructor of the frame. See lifo_object_stack::defer.

            \pre The behavior is undefined if this is not the innermost frame of the stack. */
        template <typename FUNCTION> void defer(FUNCTION && i_function)
        {
            DENSITY_ASSERT(is_innermost());
            m_stack.defer(std::forward<FUNCTION>(i_function));
        }

        /** Returns the stack of this frame, for example to open an inner frame. */
        stack_type & stack() const noexcept { return m_stack; }

      private:
        bool is_innermost() const noexcept { return m_stack.m_innermost_frame == this; }

      private:
        stack_type &                    m_stack;
        typename stack_type::mark const m_mark;
        const void * const              m_outer_frame;
    };

} // namespace density
