
[![tests](https://github.com/giucamp/density/actions/workflows/tests.yml/badge.svg?branch=master)](https://github.com/giucamp/density/actions/workflows/tests.yml)
[![Visual Studio 2017](https://ci.appveyor.com/api/projects/status/td8xk69gswc6vuct/branch/master?svg=true)](https://ci.appveyor.com/project/GiuseppeCampana/density/branch/master)

Density is a C++11 header-only library that provides:

- page-based memory management
- concurrency with parametric progression guarantee (blocking, lock-free, wait-free)
- [lifo data structures](http://giucamp.github.io/density/doc/html/index.html#lifo), useful for thread-local temporary data:
  - [lifo_array](http://giucamp.github.io/density/doc/html/classdensity_1_1lifo__array.html), an high-level container similar to variable length arrays of c99
  - [lifo_buffer](http://giucamp.github.io/density/doc/html/classdensity_1_1lifo__buffer.html), an untyped and resizable buffer 
  - [lifo_allocator](http://giucamp.github.io/density/doc/html/classdensity_1_1lifo__allocator.html), a low-level LIFO allocator
  - lifo_object_stack, a stack of objects of any type, that are destroyed all together at the end of a scope (a lifo_frame)
- [fifo data structures](http://giucamp.github.io/density/doc/html/index.html#queues), useful for inter-thread communication:

concurrency strategy|function queue|heterogeneous queue|Consumers cardinality|Producers cardinality
--------------- |------------------ |--------------------|--------------------|--------------------
single threaded   |[function_queue](http://giucamp.github.io/density/doc/html/classdensity_1_1function__queue.html)      |[heter_queue](http://giucamp.github.io/density/doc/html/classdensity_1_1heter__queue.html)| - | -
locking         |[conc_function_queue](http://giucamp.github.io/density/doc/html/classdensity_1_1conc__function__queue.html) |[conc_heter_queue](http://giucamp.github.io/density/doc/html/classdensity_1_1conc__heter__queue.html)|multiple|multiple
lock-free       |[lf_function_queue](http://giucamp.github.io/density/doc/html/classdensity_1_1lf__function__queue.html) |[lf_heter_queue](http://giucamp.github.io/density/doc/html/classdensity_1_1lf__heter__queue.html)|single/multiple|single/multiple
spin-locking    |[sp_function_queue](http://giucamp.github.io/density/doc/html/classdensity_1_1sp__function__queue.html) |[sp_heter_queue](http://giucamp.github.io/density/doc/html/classdensity_1_1sp__heter__queue.html)|single/multiple|single/multiple

With the locking queues a consumer can wait until there is an element, or until a timeout expires. The lock-free queues can do the same if
their last template argument is `waiting_enabled`. The function `close` wakes the threads that wait, so that they can terminate. With the locking queues
a consumer can also take all the elements at once, locking the mutex only once.

## Documentation
The changes of every version are listed in [history.txt](history.txt). The version 2.0 is not compatible with the previous ones.

The [overview](http://giucamp.github.io/density/doc/html/index.html) should be enough for an effective use of the library. 

This [pdf document](http://giucamp.github.io/density/doc/html/implementation.pdf) is an alternative overview that describes in detail the implementation of the library.

Of course there is a [reference documentation](http://giucamp.github.io/density/doc/html/annotated.html), generated from the master branch. This documentation also includes the results of some benchmarks.  

## Support
The library supports C++11 and all the later standards, up to C++23. It is tested with these compilers:
- g++, from the version 9 to the 15
- clang++ 18 and 21
- Msc (Visual Studio 2017 and 2022)

The library is tested on x64, x86 and arm64. Internally all the atomic operations are sequentially consistent: the weaker memory orders are disabled with a global compile-time constant, because they are not correct (see [this note](doc/thread_safety_fixes.md#a-note-on-enable_relaxed_atomics-documentation-change-only)).

The library has an extensive test program that tests all the the data-structure, in normal and exceptional paths. The test program is executed on every commit, also with the address, undefined behavior and thread sanitizers. Anyway the current version is not mature enough for critical production code. So: use it for your videogame, but not for heart surgery or landing a plane. 

In the [issues page](https://github.com/giucamp/density/issues) you can check the known issues or add some.

## How to...
The library has no dependencies and is composed only by headers, so there is nothing to build. To use it just download or clone the repository, and then add the directory "include" to your include paths.

A test program and a benchmark program are included. You can build them using cmake (3.5 or later) or Visual Studio 2017. Click [here](http://giucamp.github.io/density/doc/html/test_bench.html) for the details.

Feedback to <a href="mailto:giu.campana@gmail.com">giu.campana@gmail.com</a>
