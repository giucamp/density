
//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2018.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

#include "../test_framework/density_test_common.h"
//

#include <algorithm>
#include <cstring>
#include <density/lifo.h>
#include <density/lifo_object_stack.h>
#include <fstream>
#include <iostream>
#include <memory>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

namespace density_tests
{
    //! [lifo_array example 1]
    void concat_and_print(const char * i_str_1, const char * i_str_2)
    {
        using namespace density;

        auto const len_1 = strlen(i_str_1);
        auto const len_2 = strlen(i_str_2);

        lifo_array<char> string(len_1 + len_2 + 1);
        memcpy(string.data(), i_str_1, len_1);
        memcpy(string.data() + len_1, i_str_2, len_2);
        string[len_1 + len_2] = 0;

        std::cout << string.data() << std::endl;
    }
    //! [lifo_array example 1]

    //! [lifo example 1]
    void func(size_t i_size)
    {
        using namespace density;

        lifo_buffer buffer_1(i_size);
        assert(buffer_1.size() == i_size);

        lifo_buffer buffer_2; // now buffer_1 can't be resized until buffer_2 is destroyed
        assert(buffer_2.size() == 0);

        auto mem = buffer_2.resize(sizeof(int));
        assert(mem == buffer_2.data());
        *static_cast<int *>(mem) = 5;

        mem = buffer_2.resize(sizeof(int) * 20);
        assert(*static_cast<int *>(mem) == 5);

        lifo_array<int> other_numbers(7);
        // buffer_2.resize(20); <---- violation of the lifo constraint, other_numbers is more recent!
    }
    //! [lifo example 1]

    void lifo_array_example_2()
    {
        using namespace density;

        {
            lifo_buffer buff(100);
        }

        func(200);


        {
            //! [lifo_array example 2]
            // uninitialized array of doubles
            lifo_array<double> numbers(7);

            // initialize the array
            for (auto & num : numbers)
                num = 1.;

            // compute the sum
            auto const sum = std::accumulate(numbers.begin(), numbers.end(), 0.);
            assert(sum == 7.);

            // initialized array
            lifo_array<double> other_numbers(7, 1.);
            auto const other_sum = std::accumulate(other_numbers.begin(), other_numbers.end(), 0.);
            assert(other_sum == 7.);

            // array of class objects - they are initialized by the default constructor
            lifo_array<std::string> strings(10);
            bool                    all_empty =
              std::all_of(strings.begin(), strings.end(), [](const std::string & i_str) {
                  return i_str.empty();
              });
            assert(all_empty);
            //! [lifo_array example 2]
            (void)sum;
            (void)other_sum;
            (void)all_empty;
        }

        {
            //! [lifo_array example 3]
            struct MyStruct
            {
                lifo_array<std::string> m_strings{6};
                lifo_array<std::string> m_other_strings{6};
            };

            // In C++ array elements and struct members have lifo-compliant lifetime
            lifo_array<MyStruct> structs{10};
            lifo_array<MyStruct> other_structs{10};
            //! [lifo_array example 3]
        }
        {
            //! [lifo_array example 4]
            struct MyStruct
            {
                lifo_array<std::string> m_strings{6};
                lifo_array<std::string> m_other_strings{6};
            };

            struct MyStruct1
            {
                lifo_array<MyStruct> m_structs{6};
                lifo_array<MyStruct> m_other_structs{6};
            };

            // In C++ array elements and struct members have lifo-compliant lifetime
            lifo_array<MyStruct> structs{10};

            // Still legal, but don't go too far
            lifo_array<std::unique_ptr<MyStruct1>> other_structs{10};
            std::generate(other_structs.begin(), other_structs.end(), []() {
                return std::unique_ptr<MyStruct1>(new MyStruct1);
            });
            //! [lifo_array example 4]
        }
        {
            //! [lifo_array constructor 2]
            std::vector<int> vect{1, 2, 3};
            lifo_array<int>  array(vect.cbegin(), vect.cend());
            auto             int_sum = std::accumulate(array.begin(), array.end(), 0);
            assert(int_sum == 6);
            //! [lifo_array constructor 2]
            (void)int_sum;
        }

        {
            //! [lifo_array constructor 3]
            lifo_array<std::string> strings(10, 4, '*');
            assert(strings.size() == 10);
            bool all_stars =
              std::all_of(strings.begin(), strings.end(), [](const std::string & i_str) {
                  return i_str == "****";
              });
            assert(all_stars);
            //! [lifo_array constructor 3]
            (void)all_stars;
        }

        auto lifo_allocator_example_1 = [] {
            for (int i = 0; i < 2; i++)
            {
                //! [lifo_allocator allocate_empty 1]
                lifo_allocator<> allocator;

                auto const block = allocator.allocate_empty();
                assert(address_is_aligned(block, decltype(allocator)::alignment));

                allocator.deallocate(block, 0);
                //! [lifo_allocator allocate_empty 1]
            }
        };

        auto lifo_allocator_example_2 = [] {
            for (int i = 0; i < 2; i++)
            {
                //! [lifo_allocator allocate_empty 2]
                lifo_allocator<> allocator;
                constexpr auto   alignment = decltype(allocator)::alignment;

                auto block = allocator.allocate_empty();
                assert(address_is_aligned(block, alignment));

                block = allocator.reallocate(block, 0, alignment * 2);
                assert(address_is_aligned(block, alignment));

                allocator.deallocate(block, alignment * 2);
                //! [lifo_allocator allocate_empty 2]
            }
        };

        // test on this thread (with a non-empty data stack) and on a separate thread (with an empty data stack)
        {
            lifo_array<int> arr(4, 4);
            lifo_allocator_example_1();
        }


        {
            lifo_array<int> arr(4, 4);
            lifo_allocator_example_2();
        }
        std::thread(lifo_allocator_example_2).join();
        std::thread(lifo_allocator_example_1).join();
    }

    //! [lifo_buffer example 1]
    // concatenate and print a null terminated array of strings
    void concat_and_print(const char ** i_strings)
    {
        using namespace density;

        lifo_buffer buff;
        while (*i_strings != nullptr)
        {
            auto const curr_len =
              buff.size() > 0 ? buff.size() - 1 : 0; // discard the previous null char, if any
            auto const additional_len = strlen(*i_strings);

            buff.resize(curr_len + additional_len + 1);
            memcpy(static_cast<char *>(buff.data()) + curr_len, *i_strings, additional_len + 1);

            i_strings++;
        }

        std::cout << static_cast<char *>(buff.data()) << std::endl;
    }
    //! [lifo_buffer example 1]

    //! [lifo_object_stack example 1]
    struct Word
    {
        std::string  m_text;
        const Word * m_previous;
    };

    // prints the words of a sentence from the last to the first
    void print_reversed(density::lifo_object_stack<> & i_stack, const std::string & i_sentence)
    {
        using namespace density;

        lifo_frame<> frame(i_stack);

        const Word * last = nullptr;
        for (size_t start = 0; start < i_sentence.size();)
        {
            auto const end = std::min(i_sentence.find(' ', start), i_sentence.size());

            auto & word     = frame.emplace<Word>();
            word.m_text     = i_sentence.substr(start, end - start);
            word.m_previous = last;

            last  = &word;
            start = end + 1;
        }

        for (auto word = last; word != nullptr; word = word->m_previous)
            std::cout << word->m_text << " ";
        std::cout << std::endl;

        // here the frame destroys all the words, and then deallocates their memory
    }
    //! [lifo_object_stack example 1]

    //! [lifo_object_stack example 2]
    // The result is put on the frame of the caller, so it survives to this function
    const std::string & join(density::lifo_frame<> & i_result_frame, const char ** i_strings)
    {
        using namespace density;

        size_t length = 0;
        for (auto string = i_strings; *string != nullptr; string++)
            length += strlen(*string);

        auto & result = i_result_frame.emplace<std::string>();
        result.reserve(length);

        // the temporary objects are put on this frame. While it exists i_result_frame can't be used
        lifo_frame<> frame(i_result_frame.stack());
        auto &       upper_case = frame.emplace<std::string>();
        for (auto string = i_strings; *string != nullptr; string++)
        {
            upper_case = *string;
            for (auto & c : upper_case)
                c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
            result += upper_case;
        }
        return result;
    }
    //! [lifo_object_stack example 2]

    void lifo_object_stack_examples()
    {
        using namespace density;

        lifo_object_stack<> stack;

        print_reversed(stack, "stack the leaves object last the");

        {
            const char * strings[] = {"abc", "def", nullptr};
            lifo_frame<> frame(stack);
            auto &       joined = join(frame, strings);
            assert(joined == "ABCDEF");
            (void)joined;
        }

        {
            //! [lifo_object_stack emplace 1]
            lifo_frame<> frame(stack);

            // objects of any type, constructed with any parameter
            std::string & string = frame.emplace<std::string>(4, '*');
            assert(string == "****");

            // without parameters objects are value-initialized
            int & number = frame.emplace<int>();
            assert(number == 0);
            //! [lifo_object_stack emplace 1]
            (void)string;
            (void)number;
        }
        {
            //! [lifo_object_stack emplace_with 1]
            lifo_frame<> frame(stack);

            // the type of the object is the one returned by the function
            auto & file = frame.emplace_with([] { return std::ifstream("non_existing_file.txt"); });
            assert(!file.is_open());
            //! [lifo_object_stack emplace_with 1]
            (void)file;
        }
        {
            //! [lifo_object_stack emplace_array 1]
            lifo_frame<> frame(stack);

            size_t const count = 10;

            // uninitialized array
            int * numbers = frame.emplace_array<int>(count);
            std::iota(numbers, numbers + count, 0);
            assert(numbers[9] == 9);

            // initialized array
            double * ones = frame.emplace_array<double>(count, 1.);
            assert(ones[9] == 1.);

            // array of class objects - they are initialized by the default constructor
            std::string * strings = frame.emplace_array<std::string>(count);
            assert(strings[9].empty());
            //! [lifo_object_stack emplace_array 1]
            (void)ones;
            (void)strings;
        }
        {
            //! [lifo_object_stack defer 1]
            int open_count = 0;
            {
                lifo_frame<> frame(stack);
                for (int i = 0; i < 3; i++)
                {
                    open_count++;
                    // unlike a scope guard in a loop, this is executed at the end of the frame
                    frame.defer([&open_count] { open_count--; });
                }
                assert(open_count == 3);
            }
            assert(open_count == 0);
            //! [lifo_object_stack defer 1]
        }
        {
            //! [lifo_object_stack rewind 1]
            auto const start = stack.get_mark();

            auto pointer = std::make_shared<int>(5);
            stack.emplace<std::shared_ptr<int>>(pointer);
            assert(pointer.use_count() == 2);

            stack.rewind(start); // destroys the copy of the pointer
            assert(pointer.use_count() == 1);
            //! [lifo_object_stack rewind 1]
            (void)pointer;
        }
    }

    void lifo_examples()
    {
        lifo_object_stack_examples();

        concat_and_print("Hello", " world!");

        lifo_array_example_2();

        const char * strings[] = {"Oh, ",
                                  "Hello ",
                                  "world: ",
                                  "this ",
                                  "is ",
                                  "an ",
                                  "array ",
                                  "of ",
                                  "strings!!",
                                  nullptr};
        concat_and_print(strings);
    }

} // namespace density_tests
