
//   Copyright Giuseppe Campana (giu.campana@gmail.com) 2016-2018.
// Distributed under the Boost Software License, Version 1.0.
//    (See accompanying file LICENSE_1_0.txt or copy at
//          http://www.boost.org/LICENSE_1_0.txt)

#include "../test_framework/density_test_common.h"
//

#include "../test_framework/easy_random.h"
#include "../test_framework/exception_tests.h"
#include "../test_framework/progress.h"
#include "../test_framework/test_allocators.h"
#include "../test_framework/test_objects.h"
#include <cstring>
#include <density/lifo_object_stack.h>
#include <limits>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324) // structure was padded due to alignment specifier
#endif

namespace density_tests
{
    namespace
    {
        using namespace density;

        /** The objects that are alive, in the order in which their construction has finished. It checks that every object
            that is destroyed is the most recent one. */
        class LifoOrder
        {
          public:
            int constructed()
            {
                m_alive.push_back(m_next_id);
                return m_next_id++;
            }

            void destroyed(int i_id) noexcept
            {
                DENSITY_TEST_ASSERT(!m_alive.empty() && m_alive.back() == i_id);
                m_alive.pop_back();
                m_destroyed_count++;
            }

            size_t alive_count() const noexcept { return m_alive.size(); }

            size_t destroyed_count() const noexcept { return m_destroyed_count; }

          private:
            std::vector<int> m_alive;
            int              m_next_id         = 0;
            size_t           m_destroyed_count = 0;
        };

        /** Checks that in its scope every object which is constructed is also destroyed, even in case of exception.
            It must be declared before the frame. */
        class ScopedAliveCheck
        {
          public:
            ScopedAliveCheck(const LifoOrder & i_order)
                : m_order(i_order), m_alive_count(i_order.alive_count())
            {
            }

            ScopedAliveCheck(const ScopedAliveCheck &) = delete;
            ScopedAliveCheck & operator=(const ScopedAliveCheck &) = delete;

            ~ScopedAliveCheck() { DENSITY_TEST_ASSERT(m_order.alive_count() == m_alive_count); }

          private:
            const LifoOrder & m_order;
            size_t const      m_alive_count;
        };

        class ExpectedError : public std::exception
        {
        };

        /** Object with a content that depends on its identity, so that if two objects overlap one of them finds the error */
        template <size_t SIZE, size_t ALIGNMENT>
        class alignas(ALIGNMENT) OrderedObject : InstanceCounted
        {
          public:
            explicit OrderedObject(LifoOrder & i_order, bool i_fail = false) : m_order(i_order)
            {
                DENSITY_TEST_ASSERT(address_is_aligned(this, ALIGNMENT));
                exception_checkpoint();
                if (i_fail)
                    throw ExpectedError();
                m_id = i_order.constructed();
                std::memset(m_content, fill_byte(), SIZE);
            }

            OrderedObject(const OrderedObject &) = delete;
            OrderedObject & operator=(const OrderedObject &) = delete;

            void check() const
            {
                for (auto const byte : m_content)
                    DENSITY_TEST_ASSERT(byte == fill_byte());
            }

            ~OrderedObject()
            {
                check();
                std::memset(m_content, ~fill_byte() & 0xFF, SIZE);
                m_order.destroyed(m_id);
            }

          private:
            unsigned char fill_byte() const noexcept
            {
                return static_cast<unsigned char>(m_id * 7 + 1);
            }

          private:
            LifoOrder &   m_order;
            int           m_id;
            unsigned char m_content[SIZE];
        };

        using SmallObject = OrderedObject<8, 8>;

        /** Object that in the constructor puts other objects on the same stack, and uses them in the destructor */
        template <typename STACK> class ParentObject
        {
          public:
            ParentObject(LifoOrder & i_order, STACK & i_stack, bool i_fail = false)
                : m_first(i_stack.template emplace<SmallObject>(i_order)),
                  m_children(i_stack.template emplace_array<SmallObject>(3, i_order)),
                  m_last(i_order, i_fail)
            {
            }

            ParentObject(const ParentObject &) = delete;
            ParentObject & operator=(const ParentObject &) = delete;

            ~ParentObject()
            {
                m_first.check();
                for (size_t i = 0; i < 3; i++)
                    m_children[i].check();
            }

          private:
            SmallObject &       m_first;
            SmallObject * const m_children;
            SmallObject         m_last;
        };

        /** Element of an array that in the constructor puts other objects on the same stack. The elements are destroyed
            before all their children, so they are not in the LifoOrder. */
        template <typename STACK> class ParentElement : InstanceCounted
        {
          public:
            ParentElement(LifoOrder & i_order, STACK & i_stack)
                : m_children(i_stack.template emplace_array<SmallObject>(2, i_order)), m_value(42)
            {
                exception_checkpoint();
            }

            ParentElement(const ParentElement &) = delete;
            ParentElement & operator=(const ParentElement &) = delete;

            ~ParentElement()
            {
                DENSITY_TEST_ASSERT(m_value == 42);
                m_value = 0;
                m_children[0].check();
                m_children[1].check();
            }

          private:
            SmallObject * const m_children;
            int                 m_value;
        };

        /** Object that uses the stack also in the destructor */
        template <typename STACK> class ObjectUsingStackInDestructor
        {
          public:
            ObjectUsingStackInDestructor(LifoOrder & i_order, STACK & i_stack)
                : m_order(i_order), m_stack(i_stack), m_member(i_order)
            {
            }

            ObjectUsingStackInDestructor(const ObjectUsingStackInDestructor &) = delete;
            ObjectUsingStackInDestructor & operator=(const ObjectUsingStackInDestructor &) = delete;

            ~ObjectUsingStackInDestructor()
            {
                auto const count = m_order.alive_count();
                {
                    lifo_frame<typename STACK::underlying_allocator> frame(m_stack);
                    frame.template emplace_array<OrderedObject<900, 8>>(4, m_order);
                    std::memset(frame.allocate(5000), 42, 5000);
                }
                DENSITY_TEST_ASSERT(m_order.alive_count() == count);

                // this memory must not overlap m_member, that is still alive
                std::memset(m_stack.allocate(3000), 42, 3000);
                std::memset(m_stack.allocate(300000), 42, 300000);
                m_member.check();
            }

          private:
            LifoOrder & m_order;
            STACK &     m_stack;
            SmallObject m_member;
        };

        /** Memory without a destructor: this checks that it is not overwritten */
        class RawBlocks
        {
          public:
            void add(void * i_block, size_t i_size, size_t i_alignment)
            {
                DENSITY_TEST_ASSERT(i_block != nullptr && address_is_aligned(i_block, i_alignment));
                m_blocks.push_back(Block{static_cast<unsigned char *>(i_block), i_size});
                std::memset(i_block, fill_byte(m_blocks.size() - 1), i_size);
            }

            void check() const
            {
                for (size_t index = 0; index < m_blocks.size(); index++)
                {
                    for (size_t i = 0; i < m_blocks[index].m_size; i++)
                        DENSITY_TEST_ASSERT(m_blocks[index].m_data[i] == fill_byte(index));
                }
            }

          private:
            struct Block
            {
                unsigned char * m_data;
                size_t          m_size;
            };

            static unsigned char fill_byte(size_t i_index) noexcept
            {
                return static_cast<unsigned char>(i_index * 11 + 3);
            }

            std::vector<Block> m_blocks;
        };

        /** Counts what is allocated, and checks that everything is deallocated. The blocks have exactly the alignment that is
            requested: usually they are more aligned, and this would hide an error. */
        template <size_t PAGE_CAPACITY = default_page_capacity>
        class CountingAllocator : public basic_default_allocator<PAGE_CAPACITY>
        {
            using Base = basic_default_allocator<PAGE_CAPACITY>;

          public:
            int m_pages = 0, m_allocated_pages = 0, m_blocks = 0;

            ~CountingAllocator() { DENSITY_TEST_ASSERT(m_pages == 0 && m_blocks == 0); }

            void * allocate_page()
            {
                m_pages++;
                m_allocated_pages++;
                return Base::allocate_page();
            }

            void deallocate_page(void * i_page) noexcept
            {
                m_pages--;
                Base::deallocate_page(i_page);
            }

            void * allocate(size_t i_size, size_t i_alignment)
            {
                DENSITY_TEST_ASSERT(i_size > 0); // zero would be an overflow
                DENSITY_TEST_ASSERT(i_size % i_alignment == 0); // required by UntypedAllocator
                auto const block =
                  Base::allocate(actual_size(i_size, i_alignment), i_alignment * 2);
                m_blocks++;
                return address_add(block, i_alignment);
            }

            void deallocate(void * i_block, size_t i_size, size_t i_alignment) noexcept
            {
                m_blocks--;
                Base::deallocate(
                  address_sub(i_block, i_alignment),
                  actual_size(i_size, i_alignment),
                  i_alignment * 2);
            }

          private:
            static size_t actual_size(size_t i_size, size_t i_alignment) noexcept
            {
                return uint_upper_align(i_size + i_alignment, i_alignment * 2);
            }
        };

        /** Random operations on a stack, with nested frames */
        template <typename ALLOCATOR> class RandomTest
        {
            using Stack = lifo_object_stack<ALLOCATOR>;
            using Frame = lifo_frame<ALLOCATOR>;

          public:
            /** @param i_with_test_exceptions whether this is executed by run_exception_test. In this case nothing that
                    can throw is done in destructors. */
            RandomTest(Stack & i_stack, uint32_t i_seed, bool i_with_test_exceptions)
                : m_stack(i_stack), m_random(i_seed), m_with_test_exceptions(i_with_test_exceptions)
            {
            }

            void run(int i_max_depth)
            {
                {
                    ScopedAliveCheck check(m_order);
                    // everything on this frame lives until the end
                    Frame frame(m_stack);
                    if (m_random.get_bool())
                        frame.template emplace<SmallObject>(m_order);
                    for (int i = 0; i < 3; i++)
                        run_frame(i_max_depth);
                }
                DENSITY_TEST_ASSERT(m_order.alive_count() == 0);
            }

          private:
            void run_frame(int i_depth)
            {
                RawBlocks        blocks;
                ScopedAliveCheck check(m_order);
                auto const       top_before = m_stack.allocate(0, 1);
                {
                    Frame frame(m_stack);

                    // this is called after all the objects of the frame are destroyed: all the raw memory must be still there
                    frame.defer([&blocks] { blocks.check(); });

                    auto const count = m_random.get_int(0, m_with_test_exceptions ? 5 : 14);
                    for (int i = 0; i < count; i++)
                        do_something(frame, blocks, i_depth);

                    blocks.check();
                }
                // the memory has been given back
                auto const top_after = m_stack.allocate(0, 1);
                DENSITY_TEST_ASSERT(top_before == top_after);
            }

            void do_something(Frame & i_frame, RawBlocks & i_blocks, int i_depth)
            {
                switch (m_random.get_int(0, 16))
                {
                case 0:
                    i_frame.template emplace<OrderedObject<1, 8>>(m_order).check();
                    break;
                case 1:
                    i_frame.template emplace<OrderedObject<100, 16>>(m_order).check();
                    break;
                case 2:
                    i_frame.template emplace<OrderedObject<40, 128>>(m_order).check();
                    break;
                case 3:
                    i_frame.template emplace<OrderedObject<3000, 8>>(m_order).check();
                    break;
                case 4:
                    i_frame.template emplace<OrderedObject<70000, 8>>(m_order).check();
                    break;
                case 5:
                    i_frame.template emplace_array<OrderedObject<5, 8>>(
                      m_random.template get_int<size_t>(30), m_order);
                    break;
                case 6:
                    i_frame.template emplace_array<OrderedObject<5, 64>>(
                      m_random.template get_int<size_t>(5), m_order);
                    break;
                case 7:
                    // the constructor of every element puts its children on the stack
                    if (m_random.get_bool())
                        i_frame.template emplace<ParentObject<Stack>>(m_order, m_stack);
                    else
                        i_frame.template emplace_array<ParentElement<Stack>>(
                          m_random.template get_int<size_t>(4), m_order, m_stack);
                    break;
                case 8:
                    if (!m_with_test_exceptions)
                        i_frame.template emplace<ObjectUsingStackInDestructor<Stack>>(
                          m_order, m_stack);
                    break;
                case 9:
                {
                    int & id = i_frame.template emplace<int>(0);
                    i_frame.defer([this, &id] { m_order.destroyed(id); });
                    id = m_order.constructed();
                    break;
                }
                case 10:
                {
                    size_t const alignment = size_t(1) << m_random.get_int(0, 9);
                    size_t const max_size  = size_t(1) << m_random.get_int(0, 17);
                    size_t const size      = m_random.template get_int<size_t>(max_size);
                    i_blocks.add(i_frame.allocate(size, alignment), size, alignment);
                    break;
                }
                case 11:
                {
                    auto const size  = m_random.template get_int<size_t>(300);
                    auto const array = i_frame.template emplace_array<double>(size);
                    i_blocks.add(array, size * sizeof(double), alignof(double));
                    break;
                }
                case 14:
                    // default constructed elements
                    i_frame.template emplace_array<TestObject<50, 16>>(
                      m_random.template get_int<size_t>(4));
                    break;
                case 12:
                    fail_construction(i_frame);
                    break;
                case 13:
                {
                    // The stack can be rewound without using a frame. In case of exception i_frame destroys the objects
                    auto const alive_count = m_order.alive_count();
                    auto const mark        = m_stack.get_mark();
                    i_frame.template emplace<SmallObject>(m_order);
                    i_frame.template emplace_array<OrderedObject<500, 8>>(
                      m_random.template get_int<size_t>(5), m_order);
                    m_stack.rewind(mark);
                    DENSITY_TEST_ASSERT(m_order.alive_count() == alive_count);
                    i_frame.template emplace<SmallObject>(m_order);
                    m_stack.rewind(mark);
                    DENSITY_TEST_ASSERT(m_order.alive_count() == alive_count);
                    break;
                }
                default:
                    if (i_depth > 0)
                        run_frame(i_depth - 1);
                    break;
                }
            }

            /** A constructor that throws must leave the stack as it was */
            void fail_construction(Frame & i_frame)
            {
                ScopedAliveCheck check(m_order);
                auto const       top_before = m_stack.allocate(0, 1);
                bool             failed     = false;
                try
                {
                    switch (m_random.get_int(0, 2))
                    {
                    case 0:
                        i_frame.template emplace<OrderedObject<3000, 8>>(m_order, true);
                        break;
                    case 1:
                        // here some objects have been already put on the stack
                        i_frame.template emplace<ParentObject<Stack>>(m_order, m_stack, true);
                        break;
                    default:
                        i_frame.emplace_with([this, &i_frame]() -> int {
                            i_frame.template emplace_array<OrderedObject<2000, 8>>(9, m_order);
                            if (m_order.alive_count() > 0) // always true
                                throw ExpectedError();
                            return 0;
                        });
                        break;
                    }
                }
                catch (const ExpectedError &)
                {
                    failed = true;
                }
                DENSITY_TEST_ASSERT(failed);
                DENSITY_TEST_ASSERT(m_stack.allocate(0, 1) == top_before);
            }

          private:
            Stack &    m_stack;
            LifoOrder  m_order;
            EasyRandom m_random;
            bool const m_with_test_exceptions;
        };

        template <typename ALLOCATOR> void random_tests(QueueTesterFlags i_flags, uint32_t i_seed)
        {
            if (i_flags && QueueTesterFlags::eTestExceptions)
            {
                for (uint32_t i = 0; i < 20; i++)
                {
                    run_exception_test([i_seed, i] {
                        lifo_object_stack<ALLOCATOR> stack;
                        RandomTest<ALLOCATOR>(stack, i_seed + i, true).run(2);
                    });
                }
            }
            else
            {
                for (uint32_t i = 0; i < 100; i++)
                {
                    lifo_object_stack<ALLOCATOR> stack;
                    RandomTest<ALLOCATOR>(stack, i_seed + i, false).run(6);
                    RandomTest<ALLOCATOR>(stack, ~(i_seed + i), false).run(6); // not virgin
                }
            }
        }

        /** Appends its name to a string when it is destroyed */
        class Named
        {
          public:
            Named(std::string & i_log, char i_name) : m_log(i_log), m_name(i_name) {}
            Named(const Named &) = delete;
            Named & operator=(const Named &) = delete;
            ~Named() { m_log += m_name; }

          private:
            std::string & m_log;
            char const    m_name;
        };

        void order_tests()
        {
            std::string         log;
            lifo_object_stack<> stack;
            {
                lifo_frame<> frame(stack);
                frame.emplace<Named>(log, 'a');
                {
                    lifo_frame<> inner(frame.stack());
                    inner.emplace<Named>(log, 'b');
                    inner.emplace<Named>(log, 'c');
                }
                DENSITY_TEST_ASSERT(log == "cb");
                frame.defer([&log] { log += 'd'; });
                frame.emplace<Named>(log, 'e');
            }
            DENSITY_TEST_ASSERT(log == "cbeda");

            // the destructor of the stack destroys what is on it
            log.clear();
            {
                lifo_object_stack<> other_stack;
                other_stack.emplace<Named>(log, 'a');
                other_stack.defer([&log] { log += 'b'; });
                DENSITY_TEST_ASSERT(log.empty());
            }
            DENSITY_TEST_ASSERT(log == "ba");

            // what a destructor puts on the stack is destroyed before the older objects
            log.clear();
            {
                lifo_frame<> frame(stack);
                frame.emplace<Named>(log, 'a');
                frame.defer([&] {
                    stack.emplace<Named>(log, 'b');
                    stack.defer([&] { stack.emplace<Named>(log, 'c'); });
                });
            }
            DENSITY_TEST_ASSERT(log == "cba");
        }

        /** Puts a child on the stack, and then writes its name in upper case when it is destroyed */
        class NamedParent
        {
          public:
            NamedParent(std::string & i_log, char & io_name, lifo_object_stack<> & i_stack)
                : m_child(i_stack.emplace<Named>(i_log, io_name)),
                  m_self(i_log, static_cast<char>(io_name - 'a' + 'A'))
            {
                io_name++;
            }

          private:
            Named & m_child;
            Named   m_self;
        };

        void parent_order_tests()
        {
            std::string         log;
            char                name = 'a';
            lifo_object_stack<> stack;
            {
                lifo_frame<> frame(stack);
                frame.emplace<NamedParent>(log, name, stack);
                frame.emplace<NamedParent>(log, name, stack);
            }
            DENSITY_TEST_ASSERT(log == "BbAa");

            // all the elements are destroyed before the children
            log.clear();
            name = 'a';
            {
                lifo_frame<> frame(stack);
                frame.emplace_array<NamedParent>(3, log, name, stack);
            }
            DENSITY_TEST_ASSERT(log == "CBAcba");
        }

        void array_tests()
        {
            lifo_object_stack<> stack;
            lifo_frame<>        frame(stack);

            // elements with the same constructor parameters, also with a const type
            auto const strings = frame.emplace_array<const std::string>(5, 40, '*');
            for (size_t i = 0; i < 5; i++)
                DENSITY_TEST_ASSERT(strings[i] == std::string(40, '*'));

            // without parameters the elements are default constructed
            auto const empty_strings = frame.emplace_array<std::string>(1000);
            for (size_t i = 0; i < 1000; i++)
                DENSITY_TEST_ASSERT(empty_strings[i].empty());

            auto const numbers = frame.emplace_array<int>(5000, 7);
            for (size_t i = 0; i < 5000; i++)
                DENSITY_TEST_ASSERT(numbers[i] == 7);

            DENSITY_TEST_ASSERT(frame.emplace_array<int>(0) != nullptr);
            DENSITY_TEST_ASSERT(frame.emplace_array<std::string>(0) != nullptr);

            // the element which throws is the third
            LifoOrder order;
            struct ThirdFails
            {
                SmallObject m_object;
                ThirdFails(LifoOrder & i_order) : m_object(i_order, i_order.alive_count() == 2) {}
            };
            bool failed = false;
            try
            {
                frame.emplace_array<ThirdFails>(10, order);
            }
            catch (const ExpectedError &)
            {
                failed = true;
            }
            DENSITY_TEST_ASSERT(failed);
            DENSITY_TEST_ASSERT(order.alive_count() == 0 && order.destroyed_count() == 2);
        }

        /** The smallest object with a destructor: the effect before it needs a larger alignment */
        class ByteObject
        {
          public:
            ByteObject(char i_value) : m_value(i_value) {}
            ByteObject(const ByteObject &) = delete;
            ByteObject & operator=(const ByteObject &) = delete;
            ~ByteObject() { s_destroyed += m_value; }

            static std::string s_destroyed;

          private:
            char const m_value;
        };

        std::string ByteObject::s_destroyed;

        void small_object_tests()
        {
            static_assert(sizeof(ByteObject) == 1 && alignof(ByteObject) == 1, "");
            ByteObject::s_destroyed.clear();
            lifo_object_stack<> stack;
            {
                lifo_frame<> frame(stack);
                RawBlocks    blocks;
                for (int i = 0; i < 10; i++)
                {
                    // raw blocks that leave the top unaligned
                    blocks.add(frame.allocate(i, 1), i, 1);
                    frame.emplace<ByteObject>(static_cast<char>('a' + i));
                    blocks.add(frame.allocate(1, 1), 1, 1);
                    auto const array = frame.emplace_array<ByteObject>(2, static_cast<char>('A' + i));
                    DENSITY_TEST_ASSERT(address_diff(array + 1, array) == 1);
                }
                blocks.check();
            }
            DENSITY_TEST_ASSERT(ByteObject::s_destroyed == "JJjIIiHHhGGgFFfEEeDDdCCcBBbAAa");
        }

        void object_tests()
        {
            lifo_object_stack<> stack;
            lifo_frame<>        frame(stack);

            // trivially destructible objects have no overhead
            auto & first  = frame.emplace<int64_t>(1);
            auto & second = frame.emplace<int64_t>(2);
            DENSITY_TEST_ASSERT(&second == &first + 1 && first == 1 && second == 2);

            // without parameters objects are value-initialized
            {
                lifo_frame<> inner(stack);
                std::memset(inner.allocate(100), 42, 100);
            }
            DENSITY_TEST_ASSERT(frame.emplace<int64_t>() == 0);

            auto & text = frame.emplace<const std::string>("abc");
            static_assert(std::is_same<decltype(text), const std::string &>::value, "");
            DENSITY_TEST_ASSERT(text == "abc");

            // parameters are forwarded
            std::unique_ptr<int> pointer(new int(5));
            auto &               moved = frame.emplace<std::unique_ptr<int>>(std::move(pointer));
            DENSITY_TEST_ASSERT(pointer == nullptr && *moved == 5);

            auto & made = frame.emplace_with([] { return std::unique_ptr<int>(new int(6)); });
            static_assert(std::is_same<decltype(made), std::unique_ptr<int> &>::value, "");
            DENSITY_TEST_ASSERT(*made == 6);

#if DENSITY_CPLUSPLUS >= 201703L
            // no copy and no move
            std::string log;
            {
                lifo_frame<> inner(stack);
                inner.emplace_with([&log] { return Named(log, 'a'); });
                DENSITY_TEST_ASSERT(log.empty());
            }
            DENSITY_TEST_ASSERT(log == "a");
#endif

            // functions which can be only moved, or only called if they are not const
            struct MoveOnlyFunction
            {
                std::unique_ptr<int> m_value;
                int *                m_dest;
                int                  operator()() { return *m_dest = *m_value; }
            };
            int called = 0;
            {
                lifo_frame<> inner(stack);
                inner.defer(MoveOnlyFunction{std::unique_ptr<int>(new int(9)), &called});
                DENSITY_TEST_ASSERT(called == 0);
            }
            DENSITY_TEST_ASSERT(called == 9);
        }

        /** Blocks so large that computing their size may overflow */
        void size_overflow_tests()
        {
            lifo_object_stack<CountingAllocator<>> stack;
            auto const                             max = std::numeric_limits<size_t>::max();
            auto const                             top = stack.allocate(0, 1);

            size_t const sizes[] = {max, max - 1, max - 7, max - 100, max / 2 + 1};
            for (auto const size : sizes)
            {
                for (size_t alignment = 1; alignment <= 4096; alignment *= 2)
                {
                    bool failed = false;
                    try
                    {
                        stack.allocate(size, alignment);
                    }
                    catch (const std::bad_alloc &)
                    {
                        failed = true;
                    }
                    DENSITY_TEST_ASSERT(failed);
                }
            }

            // the alignments that would overflow when they are added to the size
            for (size_t alignment = max / 8 + 1; alignment != 0; alignment *= 2)
            {
                bool failed = false;
                try
                {
                    stack.allocate(8, alignment);
                }
                catch (const std::bad_alloc &)
                {
                    failed = true;
                }
                DENSITY_TEST_ASSERT(failed);
            }

            size_t const counts[] = {max, max / 8 + 1, max / 8 + 2, max / 8};
            for (auto const count : counts)
            {
                bool failed = false;
                try
                {
                    stack.emplace_array<int64_t>(count);
                }
                catch (const std::bad_alloc &)
                {
                    failed = true;
                }
                DENSITY_TEST_ASSERT(failed);
            }
            DENSITY_TEST_ASSERT(stack.allocate(0, 1) == top);
        }

        void memory_tests()
        {
            using Frame = lifo_frame<CountingAllocator<>>;
            lifo_object_stack<CountingAllocator<>> stack;
            auto const & allocator = stack.underlying_allocator_ref();

            // nothing is allocated until it is needed
            {
                Frame frame(stack);
            }
            DENSITY_TEST_ASSERT(allocator.m_allocated_pages == 0 && allocator.m_blocks == 0);

            // a large block needs no page
            {
                Frame frame(stack);
                std::memset(frame.allocate(1000001, 32), 42, 1000001);
                DENSITY_TEST_ASSERT(allocator.m_pages == 0 && allocator.m_blocks == 1);
            }
            DENSITY_TEST_ASSERT(allocator.m_allocated_pages == 0 && allocator.m_blocks == 0);

            // the first page is reused by all the frames
            for (int i = 0; i < 10; i++)
            {
                Frame frame(stack);
                frame.emplace<std::string>("abc");
                DENSITY_TEST_ASSERT(allocator.m_pages == 1);
            }
            DENSITY_TEST_ASSERT(allocator.m_pages == 1 && allocator.m_allocated_pages == 1);

            // the other pages are deallocated, whatever was in the frame
            auto const page_size = CountingAllocator<>::page_size;
            for (int i = 0; i < 3; i++)
            {
                Frame frame(stack);
                auto  mark = stack.get_mark();
                for (int j = 0; j < 100; j++)
                {
                    std::memset(frame.allocate(page_size / 3), 42, page_size / 3);
                    if (j % 10 == 0)
                        std::memset(frame.allocate(page_size), 42, page_size);
                }
                DENSITY_TEST_ASSERT(allocator.m_pages >= 34 && allocator.m_pages <= 51);
                DENSITY_TEST_ASSERT(allocator.m_blocks == 10);
                if (i == 1)
                {
                    stack.rewind(mark);
                    DENSITY_TEST_ASSERT(allocator.m_pages == 1 && allocator.m_blocks == 0);
                }
            }
            DENSITY_TEST_ASSERT(allocator.m_pages == 1 && allocator.m_blocks == 0);

            // when a stack becomes empty only one page is kept, and it is still usable
            {
                lifo_object_stack<CountingAllocator<>> other_stack;
                for (int i = 0; i < 3; i++)
                {
                    auto const mark = other_stack.get_mark();
                    for (int j = 0; j < 10; j++)
                        std::memset(other_stack.allocate(page_size / 3), 42, page_size / 3);
                    DENSITY_TEST_ASSERT(other_stack.underlying_allocator_ref().m_pages >= 4);
                    other_stack.rewind(mark);
                    DENSITY_TEST_ASSERT(other_stack.underlying_allocator_ref().m_pages == 1);
                }
            }

            // rewind to a mark with only a large block, and no page
            {
                lifo_object_stack<CountingAllocator<>> other_stack;
                std::memset(other_stack.allocate(page_size), 42, page_size);
                for (int i = 0; i < 3; i++)
                {
                    Frame frame(other_stack);
                    frame.emplace<std::string>("a string long enough to be on the heap");
                    std::memset(frame.allocate(page_size), 42, page_size);
                    DENSITY_TEST_ASSERT(other_stack.underlying_allocator_ref().m_pages == 1);
                }
                DENSITY_TEST_ASSERT(other_stack.underlying_allocator_ref().m_pages == 0);
                DENSITY_TEST_ASSERT(other_stack.underlying_allocator_ref().m_blocks == 1);
            }

            // after a large block the current page is still used
            {
                Frame      frame(stack);
                auto const first = static_cast<char *>(frame.allocate(8, 8));
                frame.allocate(page_size, 8);
                DENSITY_TEST_ASSERT(frame.allocate(8, 8) == first + 8);
            }
        }

#ifdef DENSITY_ADDRESS_SANITIZER
        /** What is not allocated must be poisoned, and what is allocated must not */
        void address_sanitizer_tests()
        {
            lifo_object_stack<> stack;
            auto const          first = static_cast<char *>(stack.allocate(16));
            char *              second;
            char *              in_other_page;
            {
                lifo_frame<> frame(stack);
                second = static_cast<char *>(frame.allocate(16));
                DENSITY_TEST_ASSERT(second == first + 16);
                DENSITY_TEST_ASSERT(__asan_region_is_poisoned(first, 32) == nullptr);
                DENSITY_TEST_ASSERT(__asan_address_is_poisoned(second + 16));

                // on another page
                {
                    lifo_frame<> inner(stack);
                    for (int i = 0; i < 4; i++)
                        in_other_page = static_cast<char *>(
                          inner.allocate(default_allocator::page_size / 3));
                    DENSITY_TEST_ASSERT(!__asan_address_is_poisoned(in_other_page));
                }
                DENSITY_TEST_ASSERT(__asan_region_is_poisoned(first, 32) == nullptr);
                DENSITY_TEST_ASSERT(__asan_address_is_poisoned(second + 16));
            }
            DENSITY_TEST_ASSERT(__asan_region_is_poisoned(first, 16) == nullptr);
            DENSITY_TEST_ASSERT(__asan_region_is_poisoned(first, 17) == first + 16);
            DENSITY_TEST_ASSERT(__asan_address_is_poisoned(second));

            // the page that is kept when the stack becomes empty
            lifo_object_stack<> other_stack;
            char *              block;
            {
                lifo_frame<> frame(other_stack);
                block = static_cast<char *>(frame.allocate(64));
            }
            DENSITY_TEST_ASSERT(__asan_address_is_poisoned(block));
            DENSITY_TEST_ASSERT(other_stack.allocate(64) == block);
            DENSITY_TEST_ASSERT(__asan_region_is_poisoned(block, 64) == nullptr);

            // a page that is given back must be usable by others
            void * page;
            {
                lifo_object_stack<> temporary_stack;
                page = temporary_stack.allocate(8);
            }
            (void)page;
            default_allocator allocator;
            auto const        new_page = allocator.allocate_page();
            DENSITY_TEST_ASSERT(
              __asan_region_is_poisoned(new_page, default_allocator::page_size) == nullptr);
            allocator.deallocate_page(new_page);
        }
#endif
    } // namespace

    void lifo_object_stack_tests(
      QueueTesterFlags i_flags, std::ostream & i_output, uint32_t i_random_seed)
    {
        PrintScopeDuration duration(
          i_output,
          i_flags && QueueTesterFlags::eTestExceptions ? "lifo_object_stack_tests with exceptions"
                                                       : "lifo_object_stack_tests");

        auto const seed = i_random_seed != 0 ? i_random_seed : std::random_device()();
        i_output << "lifo_object_stack_tests, seed: " << seed << std::endl;

        InstanceCounted::ScopedLeakCheck scoped_leak_check;

        if (!(i_flags && QueueTesterFlags::eTestExceptions))
        {
            order_tests();
            parent_order_tests();
            array_tests();
            object_tests();
            small_object_tests();
            size_overflow_tests();
            memory_tests();
#ifdef DENSITY_ADDRESS_SANITIZER
            address_sanitizer_tests();
#endif
        }

        random_tests<default_allocator>(i_flags, seed);
        random_tests<CountingAllocator<>>(i_flags, seed);
        random_tests<DeepTestAllocator<>>(i_flags, seed);
        random_tests<CountingAllocator<256>>(i_flags, seed);
        random_tests<DeepTestAllocator<256>>(i_flags, seed);
    }

} // namespace density_tests

#ifdef _MSC_VER
#pragma warning(pop)
#endif
