
//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2018.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

#pragma once
#include <cstdint>
#include <density/density_common.h>
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#endif

/* In C++20 the raw atomics are implemented with std::atomic_ref. The feature test macros are defined by the standard
    headers included by density_common.h. */
#if defined(__cpp_lib_atomic_ref) && defined(__cpp_concepts)
#if __cpp_lib_atomic_ref >= 201806L && __cpp_concepts >= 201907L
#define DENSITY_RAW_ATOMIC_USE_ATOMIC_REF
#endif
#endif

namespace density
{
#if defined(DENSITY_RAW_ATOMIC_USE_ATOMIC_REF)

    /* These functions are documented below, in the implementation for the previous standards. The parameters
        i_value and i_desired don't take part in the deduction of TYPE, so they can be converted to it, like with the
        overloads that are not templates (example: raw_atomic_store(&uint_var, 0)). */

    namespace detail
    {
        /** Whether the raw atomics support a type. The functions take a pointer to an ordinary variable, so the type is
            not supported if std::atomic_ref requires more than the alignment of the type. */
        template <
          typename TYPE,
          bool = std::is_trivially_copyable<TYPE>::value &&
                 std::is_same<TYPE, typename std::remove_cv<TYPE>::type>::value>
        struct RawAtomicIsSupported : std::false_type
        {
        };
        template <typename TYPE>
        struct RawAtomicIsSupported<TYPE, true>
            : std::integral_constant<
                bool,
                std::atomic_ref<TYPE>::is_always_lock_free &&
                  std::atomic_ref<TYPE>::required_alignment <= alignof(TYPE)>
        {
        };
    } // namespace detail

    template <typename TYPE>
    requires detail::RawAtomicIsSupported<TYPE>::value
    inline TYPE raw_atomic_load(
      TYPE const *      i_atomic,
      std::memory_order i_memory_order = std::memory_order_seq_cst) noexcept
    {
        DENSITY_ASSERT(address_is_aligned(i_atomic, std::atomic_ref<TYPE>::required_alignment));

        // the const_cast is necessary because std::atomic_ref does not support const types in C++20
        return std::atomic_ref<TYPE>(*const_cast<TYPE *>(i_atomic)).load(i_memory_order);
    }

    template <typename TYPE>
    requires detail::RawAtomicIsSupported<TYPE>::value
    inline void raw_atomic_store(
      TYPE *                     i_atomic,
      std::type_identity_t<TYPE> i_value,
      std::memory_order          i_memory_order = std::memory_order_seq_cst) noexcept
    {
        DENSITY_ASSERT(address_is_aligned(i_atomic, std::atomic_ref<TYPE>::required_alignment));

        std::atomic_ref<TYPE>(*i_atomic).store(i_value, i_memory_order);
    }

    template <typename TYPE>
    requires detail::RawAtomicIsSupported<TYPE>::value
    inline bool raw_atomic_compare_exchange_strong(
      TYPE *                     i_atomic,
      TYPE *                     i_expected,
      std::type_identity_t<TYPE> i_desired,
      std::memory_order          i_success,
      std::memory_order          i_failure) noexcept
    {
        DENSITY_ASSERT(address_is_aligned(i_atomic, std::atomic_ref<TYPE>::required_alignment));

        return std::atomic_ref<TYPE>(*i_atomic).compare_exchange_strong(
          *i_expected, i_desired, i_success, i_failure);
    }

    template <typename TYPE>
    requires detail::RawAtomicIsSupported<TYPE>::value
    inline bool raw_atomic_compare_exchange_weak(
      TYPE *                     i_atomic,
      TYPE *                     i_expected,
      std::type_identity_t<TYPE> i_desired,
      std::memory_order          i_success,
      std::memory_order          i_failure) noexcept
    {
        DENSITY_ASSERT(address_is_aligned(i_atomic, std::atomic_ref<TYPE>::required_alignment));

        return std::atomic_ref<TYPE>(*i_atomic).compare_exchange_weak(
          *i_expected, i_desired, i_success, i_failure);
    }

    /* With a single memory order, std::atomic_ref chooses a valid order for the failure (the failed operation is only
        a load, so it can't be memory_order_release or memory_order_acq_rel) */

    template <typename TYPE>
    requires detail::RawAtomicIsSupported<TYPE>::value
    inline bool raw_atomic_compare_exchange_strong(
      TYPE *                     i_atomic,
      TYPE *                     i_expected,
      std::type_identity_t<TYPE> i_desired,
      std::memory_order          i_memory_order = std::memory_order_seq_cst) noexcept
    {
        DENSITY_ASSERT(address_is_aligned(i_atomic, std::atomic_ref<TYPE>::required_alignment));

        return std::atomic_ref<TYPE>(*i_atomic).compare_exchange_strong(
          *i_expected, i_desired, i_memory_order);
    }

    template <typename TYPE>
    requires detail::RawAtomicIsSupported<TYPE>::value
    inline bool raw_atomic_compare_exchange_weak(
      TYPE *                     i_atomic,
      TYPE *                     i_expected,
      std::type_identity_t<TYPE> i_desired,
      std::memory_order          i_memory_order = std::memory_order_seq_cst) noexcept
    {
        DENSITY_ASSERT(address_is_aligned(i_atomic, std::atomic_ref<TYPE>::required_alignment));

        return std::atomic_ref<TYPE>(*i_atomic).compare_exchange_weak(
          *i_expected, i_desired, i_memory_order);
    }

#else // C++11, C++14 and C++17, or std::atomic_ref not available

    /** Similar to <a href="http://en.cppreference.com/w/cpp/atomic/atomic_load">std::atomic_load</a> but operates on fundamental types.
        This function has a limited support: availability depends on the compiler, the target architecture, and the type of the variable.
        \n Overloads not available are declared as deleted.
        \n The variable must be aligned to the alignment of its type. With msvc on x86 this must be requested with alignas for the
            local 64-bit variables, that otherwise may be aligned only to 4 bytes.
        <table>
        <caption id="multi_row">Availability</caption>
        <tr>
            <th style="width:130px">Compiler</th>
            <th style="width:130px">Platform</th>
            <th>Types</th>
        </tr>
        <tr>
            <td>msc</td>
            <td>x86</td>
            <td>uint32_t</td>
        </tr>
        <tr>
            <td>msc</td>
            <td>x64</td>
            <td>uint32_t, uint64_t</td>
        </tr>
        <tr>
            <td>g++/clang</td>
            <td>any</td>
            <td>uintptr_t</td>
        </tr>
        <tr>
            <td>any, with C++20 and std::atomic_ref</td>
            <td>any</td>
            <td>every trivially copyable type for which std::atomic_ref is always lock-free, and doesn't require more
                alignment than the type itself</td>
        </tr>
        </table> */
    template <typename TYPE>
    TYPE raw_atomic_load(
      TYPE const *      i_atomic,
      std::memory_order i_memory_order = std::memory_order_seq_cst) noexcept = delete;

    /** Similar to <a href="http://en.cppreference.com/w/cpp/atomic/atomic_store">std::atomic_store</a> but operates on fundamental types.
        This function has a limited support: availability depends on the compiler, the target architecture, and the type of the variable.
        \n Overloads not available are declared as deleted.
        \n The variable must be aligned to the alignment of its type. With msvc on x86 this must be requested with alignas for the
            local 64-bit variables, that otherwise may be aligned only to 4 bytes.
        <table>
        <caption id="multi_row">Availability</caption>
        <tr>
            <th style="width:130px">Compiler</th>
            <th style="width:130px">Platform</th>
            <th>Types</th>
        </tr>
        <tr>
            <td>msc</td>
            <td>x86</td>
            <td>uint32_t</td>
        </tr>
        <tr>
            <td>msc</td>
            <td>x64</td>
            <td>uint32_t, uint64_t</td>
        </tr>
        <tr>
            <td>g++/clang</td>
            <td>any</td>
            <td>uintptr_t</td>
        </tr>
        <tr>
            <td>any, with C++20 and std::atomic_ref</td>
            <td>any</td>
            <td>every trivially copyable type for which std::atomic_ref is always lock-free, and doesn't require more
                alignment than the type itself</td>
        </tr>
        </table> */
    template <typename TYPE>
    void raw_atomic_store(
      TYPE *            i_atomic,
      TYPE              i_value,
      std::memory_order i_memory_order = std::memory_order_seq_cst) noexcept = delete;

    /** Similar to <a href="http://en.cppreference.com/w/cpp/atomic/atomic/compare_exchange">std::atomic_compare_exchange_strong</a> but operates on fundamental types.
        This function has a limited support: availability depends on the compiler, the target architecture, and the type of the variable.
        \n Overloads not available are declared as deleted.
        \n The variable must be aligned to the alignment of its type. With msvc on x86 this must be requested with alignas for the
            local 64-bit variables, that otherwise may be aligned only to 4 bytes.
        <table>
        <caption id="multi_row">Availability</caption>
        <tr>
            <th style="width:130px">Compiler</th>
            <th style="width:130px">Platform</th>
            <th>Types</th>
        </tr>
        <tr>
            <td>msc</td>
            <td>x86</td>
            <td>uint32_t</td>
        </tr>
        <tr>
            <td>msc</td>
            <td>x64</td>
            <td>uint32_t, uint64_t</td>
        </tr>
        <tr>
            <td>g++/clang</td>
            <td>any</td>
            <td>uintptr_t</td>
        </tr>
        <tr>
            <td>any, with C++20 and std::atomic_ref</td>
            <td>any</td>
            <td>every trivially copyable type for which std::atomic_ref is always lock-free, and doesn't require more
                alignment than the type itself</td>
        </tr>
        </table> */
    template <typename TYPE>
    bool raw_atomic_compare_exchange_strong(
      TYPE *            i_atomic,
      TYPE *            i_expected,
      TYPE              i_desired,
      std::memory_order i_success,
      std::memory_order i_failure) noexcept = delete;

    /** Similar to <a href="http://en.cppreference.com/w/cpp/atomic/atomic/compare_exchange">std::atomic_compare_exchange_weak</a> but operates on fundamental types.
        This function has a limited support: availability depends on the compiler, the target architecture, and the type of the variable.
        \n Overloads not available are declared as deleted.
        \n The variable must be aligned to the alignment of its type. With msvc on x86 this must be requested with alignas for the
            local 64-bit variables, that otherwise may be aligned only to 4 bytes.
        <table>
        <caption id="multi_row">Availability</caption>
        <tr>
            <th style="width:130px">Compiler</th>
            <th style="width:130px">Platform</th>
            <th>Types</th>
        </tr>
        <tr>
            <td>msc</td>
            <td>x86</td>
            <td>uint32_t</td>
        </tr>
        <tr>
            <td>msc</td>
            <td>x64</td>
            <td>uint32_t, uint64_t</td>
        </tr>
        <tr>
            <td>g++/clang</td>
            <td>any</td>
            <td>uintptr_t</td>
        </tr>
        <tr>
            <td>any, with C++20 and std::atomic_ref</td>
            <td>any</td>
            <td>every trivially copyable type for which std::atomic_ref is always lock-free, and doesn't require more
                alignment than the type itself</td>
        </tr>
        </table> */
    template <typename TYPE>
    bool raw_atomic_compare_exchange_weak(
      TYPE *            i_atomic,
      TYPE *            i_expected,
      TYPE              i_desired,
      std::memory_order i_success,
      std::memory_order i_failure) noexcept = delete;

#if defined(_MSC_VER) && (defined(_M_X64) | defined(_M_IX86))

    inline uint32_t raw_atomic_load(
      uint32_t const *  i_atomic,
      std::memory_order i_memory_order = std::memory_order_seq_cst) noexcept
    {
        DENSITY_ASSUME_ALIGNED((void *)i_atomic, alignof(uint32_t));

        switch (i_memory_order)
        {
        case std::memory_order_relaxed:
            return *i_atomic;

        default:
            DENSITY_ASSUME(false); // invalid memory order
        case std::memory_order_consume:
        case std::memory_order_acquire:
        case std::memory_order_seq_cst:
        {
            auto const value = *i_atomic;
            _ReadWriteBarrier();
            return value;
        }
        }
    }

#if defined(_M_X64)
    inline uint64_t raw_atomic_load(
      uint64_t const *  i_atomic,
      std::memory_order i_memory_order = std::memory_order_seq_cst) noexcept
    {
        DENSITY_ASSUME_ALIGNED((void *)i_atomic, alignof(uint64_t));

        switch (i_memory_order)
        {
        case std::memory_order_relaxed:
            return *i_atomic;

        default:
            DENSITY_ASSUME(false); // invalid memory orders
        case std::memory_order_consume:
        case std::memory_order_acquire:
        case std::memory_order_seq_cst:
        {
            auto const value = *i_atomic;
            _ReadWriteBarrier();
            return value;
        }
        }
    }
#endif

    inline void raw_atomic_store(
      uint32_t *        i_atomic,
      uint32_t          i_value,
      std::memory_order i_memory_order = std::memory_order_seq_cst) noexcept
    {
        DENSITY_ASSUME_ALIGNED((void *)i_atomic, alignof(uint32_t));

        switch (i_memory_order)
        {
        case std::memory_order_relaxed:
            *i_atomic = i_value;
            break;

        case std::memory_order_release:
            _ReadWriteBarrier();
            *i_atomic = i_value;
            break;

        case std::memory_order_seq_cst:
            _InterlockedExchange(reinterpret_cast<long *>(i_atomic), static_cast<long>(i_value));
            break;

        default:
            DENSITY_ASSUME(false); // invalid memory order
        }
    }

#if defined(_M_X64)
    inline void raw_atomic_store(
      uint64_t *        i_atomic,
      uint64_t          i_value,
      std::memory_order i_memory_order = std::memory_order_seq_cst) noexcept
    {
        DENSITY_ASSUME_ALIGNED((void *)i_atomic, alignof(uint64_t));

        switch (i_memory_order)
        {
        case std::memory_order_relaxed:
            *i_atomic = i_value;
            break;

        case std::memory_order_release:
            _ReadWriteBarrier();
            *i_atomic = i_value;
            break;

        case std::memory_order_seq_cst:
            _InterlockedExchange64(
              reinterpret_cast<long long *>(i_atomic), static_cast<long long>(i_value));
            break;

        default:
            DENSITY_ASSUME(false); // invalid memory order
        }
    }
#endif

    inline bool raw_atomic_compare_exchange_strong(
      uint32_t *        i_atomic,
      uint32_t *        i_expected,
      uint32_t          i_desired,
      std::memory_order i_success,
      std::memory_order i_failure) noexcept
    {
        DENSITY_ASSUME_ALIGNED((void *)i_atomic, alignof(uint32_t));
        (void)i_success;
        (void)i_failure;
        long const prev_val = _InterlockedCompareExchange(
          reinterpret_cast<long *>(i_atomic), (long)i_desired, *(long *)i_expected);
        if (prev_val == *(long *)i_expected)
        {
            return true;
        }
        else
        {
            *i_expected = (long)prev_val;
            return false;
        }
    }

#if defined(_M_X64)
    inline bool raw_atomic_compare_exchange_strong(
      uint64_t *        i_atomic,
      uint64_t *        i_expected,
      uint64_t          i_desired,
      std::memory_order i_success,
      std::memory_order i_failure) noexcept
    {
        DENSITY_ASSUME_ALIGNED((void *)i_atomic, alignof(uint64_t));
        (void)i_success;
        (void)i_failure;
        long long const prev_val = _InterlockedCompareExchange64(
          reinterpret_cast<long long *>(i_atomic), (long long)i_desired, *(long long *)i_expected);
        if (prev_val == *(long long *)i_expected)
        {
            return true;
        }
        else
        {
            *i_expected = (long long)prev_val;
            return false;
        }
    }
#endif

    inline bool raw_atomic_compare_exchange_weak(
      uint32_t *        i_atomic,
      uint32_t *        i_expected,
      uint32_t          i_desired,
      std::memory_order i_success,
      std::memory_order i_failure) noexcept
    {
        return raw_atomic_compare_exchange_strong(
          i_atomic, i_expected, i_desired, i_success, i_failure);
    }

#if defined(_M_X64)

    inline bool raw_atomic_compare_exchange_weak(
      uint64_t *        i_atomic,
      uint64_t *        i_expected,
      uint64_t          i_desired,
      std::memory_order i_success,
      std::memory_order i_failure) noexcept
    {
        return raw_atomic_compare_exchange_strong(
          i_atomic, i_expected, i_desired, i_success, i_failure);
    }

#endif

#elif defined(__GNUG__) // gcc and clang

    namespace detail
    {
        inline int mem_order_cnv(std::memory_order i_order)
        {
            switch (i_order)
            {
            case std::memory_order_acq_rel:
                return __ATOMIC_ACQ_REL;
            case std::memory_order_acquire:
                return __ATOMIC_ACQUIRE;
            case std::memory_order_consume:
                return __ATOMIC_CONSUME;
            case std::memory_order_relaxed:
                return __ATOMIC_RELAXED;
            case std::memory_order_release:
                return __ATOMIC_RELEASE;
            case std::memory_order_seq_cst:
            default:
                return __ATOMIC_SEQ_CST;
            }
        }
    } // namespace detail

    inline uintptr_t raw_atomic_load(
      uintptr_t const * i_atomic,
      std::memory_order i_memory_order = std::memory_order_seq_cst) noexcept
    {
        DENSITY_ASSUME_ALIGNED((void *)i_atomic, alignof(decltype(i_atomic)));

        return __atomic_load_n(i_atomic, detail::mem_order_cnv(i_memory_order));
    }

    inline void raw_atomic_store(
      uintptr_t *       i_atomic,
      uintptr_t         i_value,
      std::memory_order i_memory_order = std::memory_order_seq_cst) noexcept
    {
        DENSITY_ASSUME_ALIGNED((void *)i_atomic, alignof(decltype(i_atomic)));

        __atomic_store_n(i_atomic, i_value, detail::mem_order_cnv(i_memory_order));
    }

    inline bool raw_atomic_compare_exchange_strong(
      uintptr_t *       i_atomic,
      uintptr_t *       i_expected,
      uintptr_t         i_desired,
      std::memory_order i_success,
      std::memory_order i_failure) noexcept
    {
        DENSITY_ASSUME_ALIGNED((void *)i_atomic, alignof(decltype(i_atomic)));

        return __atomic_compare_exchange_n(
          i_atomic,
          i_expected,
          i_desired,
          false,
          detail::mem_order_cnv(i_success),
          detail::mem_order_cnv(i_failure));
    }

    inline bool raw_atomic_compare_exchange_weak(
      uintptr_t *       i_atomic,
      uintptr_t *       i_expected,
      uintptr_t         i_desired,
      std::memory_order i_success,
      std::memory_order i_failure) noexcept
    {
        return __atomic_compare_exchange_n(
          i_atomic,
          i_expected,
          i_desired,
          true,
          detail::mem_order_cnv(i_success),
          detail::mem_order_cnv(i_failure));
    }

#endif

    /** Similar to <a href="http://en.cppreference.com/w/cpp/atomic/atomic/compare_exchange">std::atomic_compare_exchange_strong</a> but operates on fundamental types.
        This function has a limited support: availability depends on the compiler, the target architecture, and the type of the variable.
        \n Overloads not available are declared as deleted.
        \n The variable must be aligned to the alignment of its type. With msvc on x86 this must be requested with alignas for the
            local 64-bit variables, that otherwise may be aligned only to 4 bytes.
        <table>
        <caption id="multi_row">Availability</caption>
        <tr>
            <th style="width:130px">Compiler</th>
            <th style="width:130px">Platform</th>
            <th>Types</th>
        </tr>
        <tr>
            <td>msc</td>
            <td>x86</td>
            <td>uint32_t</td>
        </tr>
        <tr>
            <td>msc</td>
            <td>x64</td>
            <td>uint32_t, uint64_t</td>
        </tr>
        <tr>
            <td>g++/clang</td>
            <td>any</td>
            <td>uintptr_t</td>
        </tr>
        <tr>
            <td>any, with C++20 and std::atomic_ref</td>
            <td>any</td>
            <td>every trivially copyable type for which std::atomic_ref is always lock-free, and doesn't require more
                alignment than the type itself</td>
        </tr>
        </table> */
    template <typename TYPE>
    bool raw_atomic_compare_exchange_strong(
      TYPE *            i_atomic,
      TYPE *            i_expected,
      TYPE              i_desired,
      std::memory_order i_memory_order = std::memory_order_seq_cst) noexcept
    {
        return raw_atomic_compare_exchange_strong(
          i_atomic, i_expected, i_desired, i_memory_order, i_memory_order);
    }

    /** Similar to <a href="http://en.cppreference.com/w/cpp/atomic/atomic/compare_exchange">std::atomic_compare_exchange_weak</a> but operates on fundamental types.
        This function has a limited support: availability depends on the compiler, the target architecture, and the type of the variable.
        \n Overloads not available are declared as deleted.
        \n The variable must be aligned to the alignment of its type. With msvc on x86 this must be requested with alignas for the
            local 64-bit variables, that otherwise may be aligned only to 4 bytes.
        <table>
        <caption id="multi_row">Availability</caption>
        <tr>
            <th style="width:130px">Compiler</th>
            <th style="width:130px">Platform</th>
            <th>Types</th>
        </tr>
        <tr>
            <td>msc</td>
            <td>x86</td>
            <td>uint32_t</td>
        </tr>
        <tr>
            <td>msc</td>
            <td>x64</td>
            <td>uint32_t, uint64_t</td>
        </tr>
        <tr>
            <td>g++/clang</td>
            <td>any</td>
            <td>uintptr_t</td>
        </tr>
        <tr>
            <td>any, with C++20 and std::atomic_ref</td>
            <td>any</td>
            <td>every trivially copyable type for which std::atomic_ref is always lock-free, and doesn't require more
                alignment than the type itself</td>
        </tr>
        </table> */
    template <typename TYPE>
    bool raw_atomic_compare_exchange_weak(
      TYPE *            i_atomic,
      TYPE *            i_expected,
      TYPE              i_desired,
      std::memory_order i_memory_order = std::memory_order_seq_cst) noexcept
    {
        return raw_atomic_compare_exchange_weak(
          i_atomic, i_expected, i_desired, i_memory_order, i_memory_order);
    }

#endif // DENSITY_RAW_ATOMIC_USE_ATOMIC_REF

} // namespace density
