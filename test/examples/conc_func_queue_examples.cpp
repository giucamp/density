
//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2018.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

#include "../test_framework/density_test_common.h"
//

#include "test_framework/progress.h"
#include <assert.h>
#include <atomic>
#include <chrono>
#include <complex>
#include <density/conc_function_queue.h>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

// if assert expands to nothing, some local variable becomes unused
#if defined(_MSC_VER) && defined(NDEBUG)
#pragma warning(push)
#pragma warning(disable : 4189) // local variable is initialized but not referenced
#endif

namespace density_tests
{
    template <density::function_type_erasure ERASURE> struct ConcFunctionQueueSamples
    {
        static void func_queue_put_samples(std::ostream & i_ostream)
        {
            PrintScopeDuration dur(i_ostream, "function queue put samples");

            using namespace density;

            {
                //! [conc_function_queue push example 1]
                conc_function_queue<void(), default_allocator, ERASURE> queue;
                queue.push([] { std::cout << "Hello"; });
                queue.push([] { std::cout << " world"; });
                queue.push([] { std::cout << "!!!"; });
                queue.push([] { std::cout << std::endl; });
                while (queue.try_consume())
                    ;
                //! [conc_function_queue push example 1]
            }
            {
                //! [conc_function_queue push example 2]
                double last_val = 1.;

                auto func = [&last_val] { return last_val /= 2.; };

                conc_function_queue<double(), default_allocator, ERASURE> queue;
                for (int i = 0; i < 10; i++)
                    queue.push(func);

                while (auto const return_value = queue.try_consume())
                    std::cout << *return_value << std::endl;
                //! [conc_function_queue push example 2]
            }
            {
                //! [conc_function_queue push example 3]
#if !defined(_MSC_VER) || !defined(_M_X64) /* the size of a type must always be a multiple of
        the alignment, but in the Microsoft's compiler, on 64-bit targets, pointers to data
        member are 4 bytes big, but are aligned to 8 bytes.

        Test code:
            using T = int Struct::*;
            std::cout << sizeof(T) << std::endl;
            std::cout << alignof(T) << std::endl;
        */

                struct Struct
                {
                    int func_1() { return 1; }
                    int func_2() { return 2; }
                    int var_1 = 3;
                    int var_2 = 4;
                };

                conc_function_queue<int(Struct *)> queue;
                queue.push(&Struct::func_1);
                queue.push(&Struct::func_2);
                queue.push(&Struct::var_1);
                queue.push(&Struct::var_2);

                Struct struct_instance;

                int sum = 0;
                while (auto const return_value = queue.try_consume(&struct_instance))
                    sum += *return_value;
                assert(sum == 10);

#endif
//! [conc_function_queue push example 3]
#if !defined(_MSC_VER) || !defined(_M_X64)
                (void)sum;
#endif
            }
            {
                //! [conc_function_queue emplace example 1]
                /* This local struct is unmovable and uncopyable, so emplace is the only
                    option to add it to the queue. Note that operator () returns an int,
                    but we add it to a void() function queue. This is ok, as we are just
                    discarding the return value. */
                struct Func
                {
                    int const m_value;

                    Func(int i_value) : m_value(i_value) {}

                    Func(const Func &) = delete;
                    Func & operator=(const Func &) = delete;

                    int operator()() const
                    {
                        std::cout << m_value << std::endl;
                        return m_value;
                    }
                };

                conc_function_queue<void(), default_allocator, ERASURE> queue;
                queue.template emplace<Func>(7);

                bool const invoked = queue.try_consume();
                assert(invoked);
                //! [conc_function_queue emplace example 1]
                (void)invoked;
            }
            {
                //! [conc_function_queue start_push example 1]
                struct Func
                {
                    const char * m_string_1;
                    const char * m_string_2;

                    void operator()()
                    {
                        std::cout << m_string_1 << std::endl;
                        std::cout << m_string_2 << std::endl;
                    }
                };

                conc_function_queue<void(), default_allocator, ERASURE> queue;
                auto transaction = queue.start_push(Func{});

                // in case of exception here, since the transaction is not committed, it is discarded with no observable effects
                transaction.element().m_string_1 = transaction.raw_allocate_copy("Hello world");
                transaction.element().m_string_2 =
                  transaction.raw_allocate_copy("\t(I'm so happy)!!");

                transaction.commit();

                bool const invoked = queue.try_consume();
                assert(invoked);
                //! [conc_function_queue start_push example 1]
                (void)invoked;
            }
            {
                //! [conc_function_queue start_emplace example 1]
                struct Func
                {
                    const char * m_string_1;
                    const char * m_string_2;

                    void operator()()
                    {
                        std::cout << m_string_1 << std::endl;
                        std::cout << m_string_2 << std::endl;
                    }
                };

                conc_function_queue<void(), default_allocator, ERASURE> queue;
                auto transaction = queue.template start_emplace<Func>();

                // in case of exception here, since the transaction is not committed, it is discarded with no observable effects
                transaction.element().m_string_1 = transaction.raw_allocate_copy("Hello world");
                transaction.element().m_string_2 =
                  transaction.raw_allocate_copy("\t(I'm so happy)!!");

                transaction.commit();

                bool const invoked = queue.try_consume();
                assert(invoked);
                //! [conc_function_queue start_emplace example 1]
                (void)invoked;
            }
        }

        static void func_queue_reentrant_put_samples(std::ostream & i_ostream)
        {
            PrintScopeDuration dur(i_ostream, "concurrent function queue reentrant put samples");

            using namespace density;

            {
                //! [conc_function_queue reentrant_push example 1]
                conc_function_queue<void(), default_allocator, ERASURE> queue;
                queue.reentrant_push([] { std::cout << "Hello"; });
                queue.reentrant_push([] { std::cout << " world"; });
                queue.reentrant_push([] { std::cout << "!!!"; });
                queue.reentrant_push([] { std::cout << std::endl; });
                while (queue.try_reentrant_consume())
                    ;
                //! [conc_function_queue reentrant_push example 1]
            }
            {
                //! [conc_function_queue reentrant_push example 2]
                double last_val = 1.;

                auto func = [&last_val] { return last_val /= 2.; };

                conc_function_queue<double(), default_allocator, ERASURE> queue;
                for (int i = 0; i < 10; i++)
                    queue.reentrant_push(func);

                while (auto const return_value = queue.try_reentrant_consume())
                    std::cout << *return_value << std::endl;
                //! [conc_function_queue reentrant_push example 2]
            }
            {
                //! [conc_function_queue reentrant_emplace example 1]
                /* This local struct is unmovable and uncopyable, so emplace is the only
                    option to add it to the queue. Note that operator () returns an int,
                    but we add it to a void() function queue. This is ok, as we are just
                    discarding the return value. */
                struct Func
                {
                    int const m_value;

                    Func(int i_value) : m_value(i_value) {}

                    Func(const Func &) = delete;
                    Func & operator=(const Func &) = delete;

                    int operator()() const
                    {
                        std::cout << m_value << std::endl;
                        return m_value;
                    }
                };

                conc_function_queue<void(), default_allocator, ERASURE> queue;
                queue.template reentrant_emplace<Func>(7);

                bool const invoked = queue.try_reentrant_consume();
                assert(invoked);
                //! [conc_function_queue reentrant_emplace example 1]
                (void)invoked;
            }
            {
                //! [conc_function_queue start_reentrant_push example 1]
                struct Func
                {
                    const char * m_string_1;
                    const char * m_string_2;

                    void operator()()
                    {
                        std::cout << m_string_1 << std::endl;
                        std::cout << m_string_2 << std::endl;
                    }
                };

                conc_function_queue<void(), default_allocator, ERASURE> queue;

                auto transaction = queue.start_reentrant_push(Func{});

                // in case of exception here, since the transaction is not committed, it is discarded with no observable effects
                transaction.element().m_string_1 = transaction.raw_allocate_copy("Hello world");
                transaction.element().m_string_2 =
                  transaction.raw_allocate_copy("\t(I'm so happy)!!");

                transaction.commit();

                // now transaction is empty

                bool const invoked = queue.try_reentrant_consume();
                assert(invoked);
                //! [conc_function_queue start_reentrant_push example 1]
                (void)invoked;
            }
            {
                //! [conc_function_queue start_reentrant_emplace example 1]
                struct Func
                {
                    const char * m_string_1;
                    const char * m_string_2;

                    void operator()()
                    {
                        std::cout << m_string_1 << std::endl;
                        std::cout << m_string_2 << std::endl;
                    }
                };

                conc_function_queue<void(), default_allocator, ERASURE> queue;

                auto transaction = queue.template start_reentrant_emplace<Func>();

                // in case of exception here, since the transaction is not committed, it is discarded with no observable effects
                transaction.element().m_string_1 = transaction.raw_allocate_copy("Hello world");
                transaction.element().m_string_2 =
                  transaction.raw_allocate_copy("\t(I'm so happy)!!");

                transaction.commit();

                bool const invoked = queue.try_reentrant_consume();
                assert(invoked);
                //! [conc_function_queue start_reentrant_emplace example 1]
                (void)invoked;
            }
        }

        static void func_queue_reentrant_consume_samples(std::ostream &)
        {
            using namespace density;

            {
                //! [conc_function_queue try_consume example 1]
                conc_function_queue<
                  int(std::vector<std::string> & vect),
                  default_allocator,
                  ERASURE>
                  queue;

                queue.push([](std::vector<std::string> & vect) {
                    vect.push_back("Hello");
                    return 2;
                });

                queue.push([](std::vector<std::string> & vect) {
                    vect.push_back(" world!");
                    return 3;
                });

                std::vector<std::string> strings;

                int sum = 0;
                while (auto const return_value = queue.try_consume(strings))
                {
                    sum += *return_value;
                }

                assert(sum == 5);

                for (auto const & str : strings)
                    std::cout << str;
                std::cout << std::endl;
                //! [conc_function_queue try_consume example 1]
            }

            {
                //! [conc_function_queue try_consume example 2]
                using Queue = conc_function_queue<
                  int(std::vector<std::string> & vect),
                  default_allocator,
                  ERASURE>;
                Queue queue;

                queue.push([](std::vector<std::string> & vect) {
                    vect.push_back("Hello");
                    return 2;
                });

                queue.push([](std::vector<std::string> & vect) {
                    vect.push_back(" world!");
                    return 3;
                });

                std::vector<std::string> strings;

                // providing a cached consume_operation gives better performances
                typename Queue::consume_operation consume;

                int sum = 0;
                while (auto const return_value = queue.try_consume(consume, strings))
                {
                    sum += *return_value;
                }

                assert(sum == 5);

                for (auto const & str : strings)
                    std::cout << str;
                std::cout << std::endl;
                //! [conc_function_queue try_consume example 2]
            }

            {
                //! [conc_function_queue try_reentrant_consume example 1]
                conc_function_queue<void(), default_allocator, ERASURE> queue;

                auto func1 = [&queue] {
                    std::cout << (queue.empty() ? "The queue is empty" : "The queue is not empty")
                              << std::endl;
                };

                auto func2 = [&queue, func1] { queue.push(func1); };

                queue.push(func1);
                queue.push(func2);

                /* The callable objects we are going to invoke will access the queue, so we
                    must use a reentrant consume. Note: during the invoke of the last function
                    the queue is empty to any observer. */
                while (queue.try_reentrant_consume())
                    ;

                // Output:
                // The queue is not empty
                // The queue is empty
                //! [conc_function_queue try_reentrant_consume example 1]
            }
            {
                //! [conc_function_queue try_reentrant_consume example 2]
                conc_function_queue<void(), default_allocator, ERASURE> queue;

                auto func1 = [&queue] {
                    std::cout << (queue.empty() ? "The queue is empty" : "The queue is not empty")
                              << std::endl;
                };

                auto func2 = [&queue, func1] { queue.push(func1); };

                queue.push(func1);
                queue.push(func2);

                // providing a cached consume_operation gives much better performances
                typename decltype(queue)::reentrant_consume_operation consume;

                /* The callable objects we are going to invoke will access the queue, so we
                    must use a reentrant consume. Note: during the invoke of the last function
                    the queue is empty to any observer. */
                while (queue.try_reentrant_consume(consume))
                    ;

                // Output:
                // The queue is not empty
                // The queue is empty
                //! [conc_function_queue try_reentrant_consume example 2]
            }
            {
                //! [conc_function_queue close example 1]
                conc_function_queue<void(), default_allocator, ERASURE> queue;
                std::atomic<int> count{0};

                std::vector<std::thread> workers;
                for (int i = 0; i < 4; i++)
                    workers.emplace_back([&queue] {
                        // consume returns false when the queue is closed and has no more functions
                        while (queue.consume())
                        {
                        }
                    });

                for (int i = 0; i < 100; i++)
                    queue.push([&count] { count++; });

                queue.close(); // no function is lost
                for (auto & worker : workers)
                    worker.join();
                assert(count == 100);
                //! [conc_function_queue close example 1]
            }
            {
                //! [conc_function_queue try_take_all example 1]
                conc_function_queue<void(), default_allocator, ERASURE> queue;
                int sum = 0;
                queue.push([&sum] { sum += 40; });
                queue.push([&sum] { sum += 2; });

                // locks the mutex once, while queue.try_consume would lock it for every function
                auto functions = queue.try_take_all();
                while (functions.try_consume())
                {
                }
                assert(sum == 42);
                //! [conc_function_queue try_take_all example 1]
            }
            {
                //! [conc_function_queue try_take_all example 2]
                conc_function_queue<void()> queue; // with function_manual_clear a function can't be discarded
                int sum = 0;
                queue.push([&sum] { sum += 40; });
                queue.push([] { throw std::runtime_error("a function that fails"); });
                queue.push([&sum] { sum += 2; });

                auto functions = queue.try_take_all();
                decltype(functions)::consume_operation consume;
                int                                    failed_count = 0;
                while (!functions.empty())
                {
                    try
                    {
                        functions.try_consume(consume);
                    }
                    catch (const std::exception &)
                    {
                        failed_count++;
                        consume.commit(); // removes the function. Otherwise it would be called again
                    }
                }
                assert(sum == 42 && failed_count == 1);
                //! [conc_function_queue try_take_all example 2]
            }
            {
                //! [conc_function_queue take_all example 1]
                conc_function_queue<void(), default_allocator, ERASURE> queue;
                int sum = 0;

                std::thread worker([&queue] {
                    for (;;)
                    {
                        // waits until there is a function, and takes all the functions
                        auto functions = queue.take_all();
                        if (functions.empty())
                            break; // the queue has been closed
                        while (functions.try_consume())
                        {
                        }
                    }
                });

                for (int i = 1; i <= 100; i++)
                    queue.push([&sum, i] { sum += i; });
                queue.close();
                worker.join();
                assert(sum == 5050);
                //! [conc_function_queue take_all example 1]
            }
            {
                //! [conc_function_queue try_take_all_for example 1]
                conc_function_queue<int(int), default_allocator, ERASURE> queue;

                auto functions = queue.try_take_all_for(std::chrono::milliseconds(1));
                assert(functions.empty()); // no function in a millisecond

                queue.push([](int i_value) { return i_value * 7; });
                functions         = queue.try_take_all_for(std::chrono::milliseconds(1));
                auto const result = functions.try_consume(6);
                assert(result && *result == 42);
                //! [conc_function_queue try_take_all_for example 1]
            }
            {
                //! [conc_function_queue try_take_all_until example 1]
                conc_function_queue<void(), default_allocator, ERASURE> queue;
                int count = 0;
                queue.push([&count] { count++; });
                queue.push([&count] { count++; });

                // executes all the functions that arrive in the next 5 milliseconds
                auto const deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(5);
                for (;;)
                {
                    auto functions = queue.try_take_all_until(deadline);
                    if (functions.empty())
                        break;
                    while (functions.try_consume())
                    {
                    }
                }
                assert(count == 2);
                //! [conc_function_queue try_take_all_until example 1]
            }
            {
                //! [conc_function_queue consume example 1]
                conc_function_queue<void(), default_allocator, ERASURE> queue;
                int                                                     sum = 0;

                // waits for the functions and executes them, until the queue is closed
                std::thread worker([&queue] {
                    while (queue.consume())
                    {
                    }
                });

                queue.push([&sum] { sum += 40; });
                queue.push([&sum] { sum += 2; });
                queue.close(); // the functions that are already in the queue are executed
                worker.join();
                assert(sum == 42);
                //! [conc_function_queue consume example 1]
            }
            {
                //! [conc_function_queue try_consume_for example 1]
                conc_function_queue<int(int), default_allocator, ERASURE> queue;

                auto const result_1 = queue.try_consume_for(std::chrono::milliseconds(1), 6);
                assert(!result_1); // no function in a millisecond

                queue.push([](int i_value) { return i_value * 7; });
                auto const result_2 = queue.try_consume_for(std::chrono::milliseconds(1), 6);
                assert(result_2 && *result_2 == 42);
                //! [conc_function_queue try_consume_for example 1]
            }
            {
                //! [conc_function_queue try_consume_until example 1]
                conc_function_queue<void(), default_allocator, ERASURE> queue;
                int                                                     count = 0;
                queue.push([&count] { count++; });
                queue.push([&count] { count++; });

                // executes all the functions that arrive in the next 5 milliseconds
                auto const deadline =
                  std::chrono::steady_clock::now() + std::chrono::milliseconds(5);
                while (queue.try_consume_until(deadline))
                {
                }
                assert(count == 2);
                //! [conc_function_queue try_consume_until example 1]
            }
            {
                //! [conc_function_queue reentrant_consume example 1]
                conc_function_queue<void(), default_allocator, ERASURE> queue;
                int                                                     sum = 0;

                // waits for the functions and executes them, until the queue is closed
                std::thread worker([&queue] {
                    while (queue.reentrant_consume())
                    {
                    }
                });

                queue.push([&sum] { sum += 40; });
                queue.push([&sum] { sum += 2; });
                queue.close(); // the functions that are already in the queue are executed
                worker.join();
                assert(sum == 42);
                //! [conc_function_queue reentrant_consume example 1]
            }
            {
                //! [conc_function_queue try_reentrant_consume_for example 1]
                conc_function_queue<int(int), default_allocator, ERASURE> queue;

                auto const result_1 = queue.try_reentrant_consume_for(std::chrono::milliseconds(1), 6);
                assert(!result_1); // no function in a millisecond

                queue.push([](int i_value) { return i_value * 7; });
                auto const result_2 = queue.try_reentrant_consume_for(std::chrono::milliseconds(1), 6);
                assert(result_2 && *result_2 == 42);
                //! [conc_function_queue try_reentrant_consume_for example 1]
            }
            {
                //! [conc_function_queue try_reentrant_consume_until example 1]
                conc_function_queue<void(), default_allocator, ERASURE> queue;
                int                                                     count = 0;
                queue.push([&count] { count++; });
                queue.push([&count] { count++; });

                // executes all the functions that arrive in the next 5 milliseconds
                auto const deadline =
                  std::chrono::steady_clock::now() + std::chrono::milliseconds(5);
                while (queue.try_reentrant_consume_until(deadline))
                {
                }
                assert(count == 2);
                //! [conc_function_queue try_reentrant_consume_until example 1]
            }
        }

        static void func_queue_reentrant_misc_samples(std::ostream &)
        {
            using namespace density;

            {
                //! [conc_function_queue default construct example 1]
                conc_function_queue<int(float, double), default_allocator, ERASURE> queue;
                assert(queue.empty());
                //! [conc_function_queue default construct example 1]
            }

            {
                //! [conc_function_queue move construct example 1]
                conc_function_queue<int(), default_allocator, ERASURE> queue;
                queue.push([] { return 6; });

                auto queue_1(std::move(queue));
                assert(queue.empty());

                auto result = queue_1.try_consume();
                assert(result && *result == 6);
                //! [conc_function_queue move construct example 1]
            }

            {
                //! [conc_function_queue move assign example 1]
                conc_function_queue<int(), default_allocator, ERASURE> queue, queue_1;
                queue.push([] { return 6; });

                queue_1 = std::move(queue);

                auto result = queue_1.try_consume();
                assert(result && *result == 6);
                //! [conc_function_queue move assign example 1]
            }


            {
                //! [conc_function_queue swap example 1]
                conc_function_queue<int(), default_allocator, ERASURE> queue, queue_1;
                queue.push([] { return 6; });

                std::swap(queue, queue_1);
                assert(queue.empty());

                auto result = queue_1.try_consume();
                assert(result && *result == 6);
                //! [conc_function_queue swap example 1]
            }

            {
                //! [conc_function_queue clear example 1]
                conc_function_queue<int(), default_allocator, function_standard_erasure> queue;
                queue.push([] { return 6; });
                queue.clear();
                assert(queue.empty());
                //! [conc_function_queue clear example 1]
            }
        }

        static void func_queue_samples(std::ostream & i_ostream)
        {
            func_queue_reentrant_misc_samples(i_ostream);
            func_queue_put_samples(i_ostream);
            func_queue_reentrant_put_samples(i_ostream);
            func_queue_reentrant_consume_samples(i_ostream);
        }
    };


    void conc_func_queue_samples(std::ostream & i_ostream)
    {
        ConcFunctionQueueSamples<density::function_standard_erasure>::func_queue_samples(i_ostream);
        ConcFunctionQueueSamples<density::function_manual_clear>::func_queue_samples(i_ostream);
    }


} // namespace density_tests

#if defined(_MSC_VER) && defined(NDEBUG)
#pragma warning(pop)
#endif
