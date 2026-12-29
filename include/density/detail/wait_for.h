
//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2026.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

#pragma once
#include <chrono>

namespace density
{
    namespace detail
    {
        /** \internal Implements a wait with a timeout, using one of these functions:
            - i_try(), if the timeout is zero or negative
            - i_wait_until(deadline), where deadline is a time_point of std::chrono::steady_clock
            - i_wait(), if the timeout is very long
            Returns whether the wait was successful. i_wait is always successful, so its return value is ignored. */
        template <
          typename REP,
          typename PERIOD,
          typename TRY,
          typename WAIT_UNTIL,
          typename WAIT>
        bool wait_for(
          const std::chrono::duration<REP, PERIOD> & i_timeout,
          TRY                                        i_try,
          WAIT_UNTIL                                 i_wait_until,
          WAIT                                       i_wait) noexcept
        {
            using Clock          = std::chrono::steady_clock;
            double const seconds = std::chrono::duration<double>(i_timeout).count();
            if (seconds <= 0)
                return i_try();

            /* The sum of the current time and a very long timeout, like std::chrono::hours::max(), would overflow. Ten
                years are the same as forever. */
            if (seconds > 10. * 365 * 24 * 60 * 60)
            {
                i_wait();
                return true;
            }

            // duration_cast rounds towards zero: with an additional tick the wait is never shorter than the timeout
            auto const timeout = std::chrono::duration_cast<Clock::duration>(i_timeout);
            return i_wait_until(Clock::now() + timeout + Clock::duration(1));
        }

    } // namespace detail

} // namespace density
