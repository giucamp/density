
//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2018.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

#pragma once
#include <cstdlib>
#include <type_traits>
#include <utility>

/*! \file */

/** Assert used to detect user errors that causes undefined behavior */
#if !defined(DENSITY_ASSERT)
#if defined(DENSITY_DEBUG)
#define DENSITY_ASSERT DENSITY_CHECKING_ASSERT
#else
#define DENSITY_ASSERT(...) ((void)(0))
#endif
#endif

/** Assert used to detect bugs of the library that causes undefined behavior */
#if !defined(DENSITY_ASSERT_INTERNAL)
#if defined(DENSITY_DEBUG_INTERNAL)
#define DENSITY_ASSERT_INTERNAL DENSITY_CHECKING_ASSERT
#else
#define DENSITY_ASSERT_INTERNAL(...) ((void)(0))
#endif
#endif

/** Macro that tells an invariant to the compiler as hint for the optimizer. */
#if defined(DENSITY_DEBUG)
#define DENSITY_ASSUME DENSITY_CHECKING_ASSERT
#else
#if defined(__clang__)
#define DENSITY_ASSUME(bool_expr, ...)                                                             \
    _Pragma("clang diagnostic push") _Pragma("clang diagnostic ignored \"-Wassume\"")              \
      __builtin_assume((bool_expr)) _Pragma("clang diagnostic pop")
#elif defined(_MSC_VER)
#define DENSITY_ASSUME(bool_expr, ...) __assume((bool_expr))
#elif defined(__GNUC__)
// https://stackoverflow.com/questions/25667901/assume-clause-in-gcc
#define DENSITY_ASSUME(bool_expr, ...) (!(bool_expr) ? __builtin_unreachable() : (void)0)
#else
#define DENSITY_ASSUME(bool_expr, ...) (void)0
#endif
#endif

/** Macro used to enforce the alignment of a pointer as an invariant. */
#if defined(DENSITY_DEBUG)
#define DENSITY_ASSUME_ALIGNED(address, constexpr_alignment)                                       \
    DENSITY_ASSERT(::density::address_is_aligned(                                                  \
      (address), ::density::detail::ConstSizeT<(constexpr_alignment)>::value))
#elif defined(__GNUC__)
#define DENSITY_ASSUME_ALIGNED(address, constexpr_alignment)                                       \
    ((void)__builtin_assume_aligned(address, constexpr_alignment))
#else
#define DENSITY_ASSUME_ALIGNED(address, constexpr_alignment)                                       \
    DENSITY_ASSUME((uintptr_t(address) & ((constexpr_alignment)-1)) == 0)
#endif

#if defined(DENSITY_DEBUG)
#define DENSITY_ASSUME_UINT_ALIGNED(address, constexpr_alignment)                                  \
    DENSITY_ASSERT(::density::uint_is_aligned(                                                     \
      (address), ::density::detail::ConstSizeT<(constexpr_alignment)>::value))
#else
#define DENSITY_ASSUME_UINT_ALIGNED(address, constexpr_alignment)                                  \
    DENSITY_ASSUME(((address) & ((constexpr_alignment)-1)) == 0)
#endif

/** Macro that tells to the compiler that a condition is true in most cases. This is just an hint to the optimizer.
    Note: the expression must be free of side effects, and is evaluated exactly once. */
#if defined(__GNUC__) && !defined(_MSC_VER)
#define DENSITY_LIKELY(bool_expr) (__builtin_expect(!!(bool_expr), 1))
#else
#define DENSITY_LIKELY(bool_expr) (bool_expr)
#endif

/** Macro used in some circumstances to avoid inlining of a function, for
        example because the call handles a somewhat rare slow path. */
#ifdef _MSC_VER
#define DENSITY_NO_INLINE __declspec(noinline)
#elif defined(__GNUC__)
#define DENSITY_NO_INLINE __attribute__((noinline))
#else
#define DENSITY_NO_INLINE
#endif

/** \def DENSITY_POISON_MEMORY(address, size) Tells the address sanitizer that a range of memory must not be accessed, until
        DENSITY_UNPOISON_MEMORY is used on it. An access is reported as an error. It is used on the memory that is free
        for the user, but that is still owned by the library.
        Without the address sanitizer it does nothing, and the arguments are not evaluated.
    \def DENSITY_UNPOISON_MEMORY(address, size) Tells the address sanitizer that a range of memory can be accessed again. */
#if !defined(DENSITY_POISON_MEMORY) && !defined(DENSITY_UNPOISON_MEMORY)
#if defined(__SANITIZE_ADDRESS__) // gcc and msvc
#define DENSITY_ADDRESS_SANITIZER
#elif defined(__has_feature) // clang
#if __has_feature(address_sanitizer)
#define DENSITY_ADDRESS_SANITIZER
#endif
#endif
#if defined(DENSITY_ADDRESS_SANITIZER)
#include <sanitizer/asan_interface.h>
#define DENSITY_POISON_MEMORY(address, size) __asan_poison_memory_region((address), (size))
#define DENSITY_UNPOISON_MEMORY(address, size) __asan_unpoison_memory_region((address), (size))
#else
#define DENSITY_POISON_MEMORY(address, size) ((void)0)
#define DENSITY_UNPOISON_MEMORY(address, size) ((void)0)
#endif
#endif

/** Assert that on failure should cause an halt of the program. Used only locally in this header. */
#ifdef _MSC_VER
#define DENSITY_CHECKING_ASSERT(bool_expr, ...) (!(bool_expr) ? __debugbreak() : (void)0)
#elif defined(__GNUC__)
#define DENSITY_CHECKING_ASSERT(bool_expr, ...) (!(bool_expr) ? __builtin_trap() : (void)0)
#else
#define DENSITY_CHECKING_ASSERT(bool_expr, ...) (!(bool_expr) ? std::abort() : (void)0)
#endif

namespace density
{
    /** Alignment used by some concurrent data structure to avoid false sharing of cache lines. It must be a power of 2.

        This is a configuration variable, intended to be customized by the user of the library. The default value is 64.

        If a C++17 compiler is available, this constant may be defined as
        [std::hardware_destructive_interference_size](http://en.cppreference.com/w/cpp/thread/hardware_destructive_interference_size). */
    constexpr size_t destructive_interference_size = 64;

    /** Capacity (in bytes) of the pages managed by density::default_allocator. Note: the actual usable size is slightly smaller.
        This constant must be a power of 2.

        This is a configuration variable, intended to be customized by the user of the library. The default value is 1024 * 64. */
    constexpr size_t default_page_capacity = 1024 * 64;

    /** In this version of the library relaxed atomic operations are disabled: all the
        internal memory-order constants (detail::mem_relaxed, mem_acquire, mem_release,
        mem_acq_rel) map to std::memory_order_seq_cst.

        Warning: do not set this constant to true. With the orderings currently declared
        in the implementation the data structures are not just untested on weakly-ordered
        architectures, they are unsound even in the abstract C++ memory model (compiler
        reordering alone can break them on x86 too). In particular:
        - every pin-and-validate handshake (consumers in begin_iteration/move_next,
          producers in get_or_allocate_next_page) is a store-load pattern that requires
          sequential consistency between the pin increment and the validating load, and
          between the deallocation-side zeroing/push and the pin-count check;
        - the multiple-consumer head loads ControlBlock::m_next with mem_relaxed, where
          an acquire is needed to see the content of newly linked (zeroed) pages;
        - on MSVC, before C++20, raw_atomic_load with memory_order_relaxed is a plain
          non-volatile load with no compiler barrier, so loops of relaxed loads can be
          hoisted. In C++20 the raw atomics use std::atomic_ref. */
    constexpr bool enable_relaxed_atomics = false;

    template <size_t PAGE_CAPACITY_AND_ALIGNMENT> class basic_default_allocator;

    /** Allocator type the data stack is built upon. It must satisfy the requirements of both \ref UntypedAllocator_requirements "UntypedAllocator"
        and \ref PagedAllocator_requirements "PagedAllocator" */
    using data_stack_underlying_allocator = basic_default_allocator<default_page_capacity>;

/** \def DENSITY_USER_DATA_STACK If defined enables the user data stack. */
#ifdef DENSITY_USER_DATA_STACK
    namespace user_data_stack
    {
        constexpr size_t alignment = alignof(void *);

        void * allocate(size_t i_size);

        void * allocate_empty() noexcept;

        void * reallocate(void * i_block, size_t i_old_size, size_t i_new_size);

        void deallocate(void * i_block, size_t i_size) noexcept;
    } // namespace user_data_stack
#endif

    /* Very minimal implementation of std::optional, that can be used as target for density::optional. */
    template <typename TYPE> class builtin_optional
    {
      public:
        builtin_optional() noexcept = default;

        /* The enable_if excludes builtin_optional itself, otherwise this constructor
            would hijack copy/move construction from non-const lvalues. */
        template <
          typename OTHER_TYPE,
          typename = typename std::enable_if<!std::is_same<
            typename std::decay<OTHER_TYPE>::type,
            builtin_optional>::value>::type>
        builtin_optional(OTHER_TYPE && i_value) : m_has_value(true)
        {
            new (&m_storage) TYPE(std::forward<OTHER_TYPE>(i_value));
        }

        builtin_optional(const builtin_optional & i_source) : m_has_value(i_source.m_has_value)
        {
            if (m_has_value)
            {
                new (&m_storage) TYPE(*i_source.ptr());
            }
        }

        builtin_optional(builtin_optional && i_source) : m_has_value(i_source.m_has_value)
        {
            if (m_has_value)
                new (&m_storage) TYPE(std::move(*i_source.ptr()));
        }

        builtin_optional & operator=(const builtin_optional & i_source)
        {
            builtin_optional copy(i_source);
            swap(*this, copy);
            return *this;
        }

        builtin_optional & operator=(builtin_optional && i_source) noexcept
        {
            swap(*this, i_source);
            return *this;
        }

        TYPE *       operator->() noexcept { return ptr(); }
        const TYPE * operator->() const noexcept { return ptr(); }
        TYPE &       operator*() noexcept { return *ptr(); }
        const TYPE & operator*() const noexcept { return *ptr(); }

        explicit operator bool() const noexcept { return m_has_value; }

        ~builtin_optional()
        {
            if (m_has_value)
                ptr()->TYPE::~TYPE();
        }

        friend void swap(builtin_optional & i_first, builtin_optional & i_second) noexcept
        {
            using std::swap;
            swap(i_first.m_has_value, i_second.m_has_value);
            if (i_first.m_has_value && i_second.m_has_value)
            {
                swap(*i_first.ptr(), *i_second.ptr());
            }
            else if (i_first.m_has_value)
            {
                new (i_first.ptr()) TYPE(std::move(*i_second.ptr()));
                i_second.ptr()->TYPE::~TYPE();
            }
            else if (i_second.m_has_value)
            {
                new (i_second.ptr()) TYPE(std::move(*i_first.ptr()));
                i_first.ptr()->TYPE::~TYPE();
            }
        }

      private:
        TYPE *       ptr() noexcept { return reinterpret_cast<TYPE *>(&m_storage); }
        const TYPE * ptr() const noexcept { return reinterpret_cast<const TYPE *>(&m_storage); }

      private:
        typename std::aligned_storage<sizeof(TYPE), alignof(TYPE)>::type m_storage;
        bool                                                             m_has_value = false;
    };

    /** Alias to an implementation of optional. By default a minimal implementation of optional is used, but
        it can be replaced by the C++17 standard one, if available. */
    template <typename TYPE> using optional = builtin_optional<TYPE>;

    namespace detail
    {
        template <size_t VALUE> struct ConstSizeT
        {
            constexpr static size_t value = VALUE;
        };
    } // namespace detail

} // namespace density
