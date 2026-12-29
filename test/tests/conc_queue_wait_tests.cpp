//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2026.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

#include "queue_wait_tests.h"

//

#include "../test_framework/progress.h"
#include <density/conc_function_queue.h>
#include <density/conc_heter_queue.h>
#include <ostream>

namespace density_tests
{
    namespace
    {
        template <typename SIGNATURE>
        using ConcFunctionQueue = density::conc_function_queue<SIGNATURE>;
    }

    /** Tests for the functions of conc_heter_queue and conc_function_queue that wait for an element. */
    void conc_queue_wait_tests(std::ostream & i_ostream)
    {
        using namespace wait_tests;
        using Queue             = density::conc_heter_queue<RuntimeType>;
        using QueueNonReentrant = NonReentrant<Queue>;
        using QueueReentrant    = Reentrant<Queue>;

        PrintScopeDuration dur(i_ostream, "concurrent queues wait tests");

        common_tests<QueueNonReentrant>();
        common_tests<QueueReentrant>();
        close_race_test<QueueNonReentrant>(4, 1000);
        close_race_test<QueueReentrant>(4, 1000);
        close_and_cancel_test<QueueNonReentrant, QueueReentrant>();
        close_and_cancel_test<QueueReentrant, QueueReentrant>();
        consume_cancel_wakes_test<QueueNonReentrant, QueueNonReentrant>();
        consume_cancel_wakes_test<QueueNonReentrant, QueueReentrant>();
        consume_cancel_wakes_test<QueueReentrant, QueueReentrant>();
        destroy_after_consume_test<QueueNonReentrant>();
        destroy_after_consume_test<QueueReentrant>();
        no_busy_wait_test<Queue>();
        function_queue_test<FunctionNonReentrant, ConcFunctionQueue>();
        function_queue_test<FunctionReentrant, ConcFunctionQueue>();

        stress_test<Queue>(thread_count() / 2, thread_count() / 2, 4000);
        stress_test<Queue>(1, thread_count() - 1, 20000);
        stress_test<Queue>(thread_count() - 1, 1, 2000);
        function_queue_pool_test<ConcFunctionQueue>(thread_count());
    }
} // namespace density_tests
