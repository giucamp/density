# Benchmark of the concurrent queues under contention

This document compares the blocking queue (`conc_heter_queue`), the spin-locking queue (`sp_heter_queue`) and the
lock-free queue (`lf_heter_queue`), with different options and different levels of contention. The program is
[bench/queue_contention_bench.cpp](../bench/queue_contention_bench.cpp).

## Summary

- **The lock-free queue clearly beats the blocking one** with one producer and one consumer, when the threads do some work
  between the operations, and when consuming an element takes time.
- **With one thread they are almost the same**: a mutex without contention costs very little.
- **From 3 to 8 threads that do nothing else** the blocking queue is as fast as the lock-free one, or faster.
- **With more threads than cores the default lock-free queue is the slowest**, and some operations take a very long time.
- **`consistency_relaxed` is faster than the default** in the tests of the first table, up to 59%, except with 4 threads doing
  other work, where they are the same. It is worth using if the order between different threads doesn't matter. With a
  single producer and a single consumer it is slower.
- **The spin-locking queue is the fastest in most of the tests with many threads**, but this depends on yielding
  while it waits, which is not the default with MSVC on x86 and x64.

![Throughput of the concurrent queues by number of threads](queue_contention_benchmark.png)

## Results

Millions of elements put and consumed per second (median of 8 executions). The best of every row is in bold.
"Relaxed" is `lf_heter_queue` with `consistency_relaxed`; all the queues support multiple producers and multiple consumers.

| Contention | Blocking | Spin-locking | Lock-free | Lock-free relaxed |
|---|---|---|---|---|
| **None**: 1 thread | 33.0 | 31.3 | 29.9 | **33.4** |
| **Low**: 1 producer, 1 consumer | 6.56 | 30.2 | 58.2 | **61.5** |
| **Low**: 4 threads, about 2 µs of other work per element (limit 2.09) | 1.57 | 1.87 | 1.94 | **1.95** |
| **High**: 16 threads | 1.84 | **3.32** | 2.28 | 2.62 |
| **High**: 8 producers, 8 consumers | 3.3 (*) | 4.74 | 3.69 | **4.90** |
| **High**: 32 threads | 1.57 | **2.88** | 1.76 | 2.52 |
| **High**: 16 threads, about 1 µs to consume an element | 0.49 | 2.54 | 2.52 | **3.13** |
| **More threads than cores**: 128 threads | 1.57 | **3.51** | 0.60 | 0.95 |

(*) Median of 30 more executions, because this result is noisy: they went from 2.89 to 4.06. The first 8 executions gave
3.71.

Other results that change a lot from an execution to another are, with one producer and one consumer, the blocking queue
(4.94 - 8.66) and the spin-locking one (20.0 - 57.8), and with 128 threads the two lock-free
ones (0.31 - 0.82, and 0.80 - 1.15 with `consistency_relaxed`). In the other results of the table the difference between the
best and the worst execution is 13% or less.

### Cost of the support for waiting of the blocking queue

These results were measured before `conc_heter_queue` could wait for an element (`start_consume` and the similar
functions). When no thread waits, the difference is small. These are the medians of 13 alternate executions of the two
versions (180 ms each, compiled with `-O3`), in millions of elements per second:

| Test | Non-reentrant, before | after | Reentrant, before | after |
|---|---|---|---|---|
| 1 thread, `pairs` | 29.6 | 29.0 | 22.7 | 22.4 |
| 1 thread, `batch` | 30.6 | 30.1 | 23.4 | 23.2 |
| 8 threads, `pairs` | 5.13 | 5.12 | 2.37 | 2.43 |
| 32 threads, `pairs` | 1.44 | 1.55 | 0.70 | 0.70 |
| 16 producers, 16 consumers | 1.54 | 1.72 | 0.81 | 0.82 |

With one thread the cost is between 1% and 2%. With 8 and 32 threads the differences are similar to the ones between two
executions of the same version. With one producer and one consumer the results change too much from an execution to
another to say anything.

### Waiting with the lock-free queue

The last template parameter of `lf_heter_queue` can enable the functions that wait for an element (`waiting_enabled`). By
default they are disabled: in this case gcc 15 and clang 21 generate the same machine code as before this parameter was added.

This is the cost of enabling them when no thread waits, in millions of elements per second (median of 13 alternate executions,
100 ms each):

| Test | Disabled | Enabled | Difference |
|---|---|---|---|
| 1 thread, `pairs` | 30.0 | 29.5 | -1.6% |
| 1 thread, `batch` | 34.8 | 32.3 | -7.1% |
| 1 producer, 1 consumer | 56.2 | 61.4 | +9.3% |
| 8 threads, `pairs` | 4.30 | 4.07 | -5.3% |
| 16 threads, `pairs` | 2.36 | 2.31 | -1.8% |
| 32 threads, `pairs` | 1.77 | 1.80 | +2.1% |
| 8 producers, 8 consumers | 3.70 | 3.70 | +0.2% |
| 1 thread, `pairs`, single producer and consumer | 56.1 | 41.6 | -25.8% |

Enabling the option adds the read of an atomic variable to every put. With one thread, a single producer and a single
consumer this is about 6 ns per element, that is a lot compared to the 18 ns of the whole put and consume. In the other tests the
difference is less than 10%, sometimes in favor of the queue that can wait.

In the next table the consumers wait when the queue is empty, instead of trying again continuously. Between parentheses there is the average number
of logical processors used by the program (median of 7 executions, 120 ms each):

| Producers + consumers | Lock-free, polling | Lock-free, waiting | Blocking, polling | Blocking, waiting |
|---|---|---|---|---|
| 1 + 1 | 56.3 (2.0) | 56.3 (2.0) | 5.03 (2.0) | 4.21 (2.0) |
| 1 + 7 | 5.35 (8.0) | 5.37 (8.0) | 1.58 (7.2) | 0.83 (4.4) |
| 1 + 31 | 1.67 (32.0) | 0.64 (5.0) | 0.24 (30.9) | 0.31 (4.8) |
| 4 + 28 | 1.80 (32.0) | 1.62 (30.2) | 0.63 (30.5) | 0.31 (9.0) |
| 16 + 16 | 2.22 (32.0) | 1.93 (31.0) | 1.73 (30.0) | 1.08 (29.6) |
| 28 + 4 | 2.00 (32.0) | 2.47 (30.0) | 1.76 (30.5) | 1.29 (30.7) |

- **If the consumers are too many, waiting frees the processors**: with 1 producer and 31 consumers the lock-free queue uses 5
  processors instead of 32. The throughput is lower (0.64 instead of 1.67), because the producer has to wake the threads.
- **If the consumers seldom find the queue empty** waiting doesn't change much, like with 1 producer and up to 7 consumers.
- In the other cases the difference goes from -13% to +23%. The result with 4 producers and 28 consumers is noisy: the
  executions went from 0.62 to 1.84.
- In these tests the lock-free queue that waits is faster than the blocking queue that waits, from 1.8 to 13 times.

### Throughput by number of threads

These are the values of the chart: every thread puts an element and then consumes one, with no other work (median of 5
executions).

| Threads | Blocking | Spin-locking | Lock-free | Lock-free relaxed |
|---|---|---|---|---|
| 1 | 33.0 | 31.3 | 29.9 | 33.2 |
| 2 | 5.35 | 17.8 | 7.04 | 7.86 |
| 3 | 7.83 | 13.8 | 6.01 | 6.96 |
| 4 | 6.76 | 11.9 | 6.11 | 6.74 |
| 6 | 5.89 | 9.50 | 5.56 | 5.75 |
| 8 | 5.08 | 8.24 | 4.17 | 4.96 |
| 12 | 2.02 | 3.72 | 2.54 | 2.77 |
| 16 | 1.88 | 3.36 | 2.28 | 2.62 |
| 24 | 1.72 | 3.21 | 2.03 | 2.58 |
| 32 | 1.63 | 2.85 | 1.80 | 2.52 |
| 48 | 1.50 | 3.15 | 1.19 | 1.89 |
| 64 | 1.57 | 3.49 | 1.04 | 1.67 |
| 128 | 1.61 | 3.48 | 0.55 | 0.86 |

All the queues lose a lot between 8 and 12 threads. This CPU has two groups of 8 cores, each with its own L3 cache, and up
to 8 threads all of them are in the first group.

### Latency

Duration of an operation in microseconds, median / 99th percentile. These executions are separate from the others, because
the calls to the clock slow down the threads.

| | Blocking | Spin-locking | Lock-free | Lock-free relaxed |
|---|---|---|---|---|
| Put, 4 threads with other work | 0.10 / 1.79 | 0.10 / 1.02 | 0.10 / 0.26 | 0.09 / 0.11 |
| Consume, 4 threads with other work | 0.12 / 1.79 | 0.13 / 0.34 | 0.13 / 0.34 | 0.14 / 0.38 |
| Put, 16 threads | 4.10 / 32.8 | 3.46 / 25.6 | 3.84 / 30.7 | 0.22 / 0.42 |
| Consume, 16 threads | 4.61 / 32.8 | 0.11 / 0.74 | 0.32 / 3.84 | 4.61 / 16.4 |
| Put, 128 threads | 8.70 / 590 | 19.5 / 262 | 0.20 / 17.4 | 0.21 / 0.80 |
| Consume, 128 threads | 10.2 / 590 | 0.18 / 1.34 | 4.35 / 8389 | 10.2 / 557 |

With 128 threads a put in 10,000 takes more than 168 ms with the lock-free queue, and
1.4 ms with the blocking one. The lock-free queue is also unfair: the slowest thread does about
5% of the operations of the fastest, against 68% for the blocking queue.

## Effect of the options

- **`consistency_relaxed`** is 12% faster with 1 thread, 15% with 16 and 43% with 32. With 16 threads the puts are much
  faster, but the median consume is slower (see the latencies). It is slower than the default with a single producer and a
  single consumer (46.2 against 57.0 with one thread), and when one thread does 1000 puts and then 1000 consumes (33.1
  against 35.6).
- **Single producer and single consumer** (`concurrency_single`): with one thread 57.0, against 29.9 of the default. With two
  threads it is unstable, and usually slower than the default: 30.3 (27.5 - 41.3) against 58.2. The reason has
  not been investigated.
- **Reusing the same `consume_operation`**, instead of creating a new one every time, is 24% faster with one producer and one
  consumer, and doesn't help with 16 threads.
- **Elements of 256 bytes** instead of 8, with 16 threads: the blocking queue goes from 1.84 to 1.29. The others change by less
  than 4%.
- **Reentrant operations** of the blocking queue, with 16 threads: 0.86 instead of 1.84, because they lock the mutex twice. They are
  better if consuming takes time (0.67 instead of 0.49), because the mutex is not locked in the meanwhile.
- **Busy wait of the spin-locking queue**: the default yields the thread. With a pause instruction the throughput goes from
  3.32 to 1.65 with 16 threads, and from 3.51 to 0.24 with 128. With MSVC on x86 and x64 the default is the pause.

## How it was measured

The measures were taken before the last change of the consumers of `lf_heter_queue` and `sp_heter_queue`, for the queues
with more than 64 puts in progress at the same time (see Bug 11 in [thread_safety_fixes.md](thread_safety_fixes.md)). Some
scenarios were repeated after that change: with this compiler the default lock-free queue is 5% slower with 1 producer and 1
consumer, and 7% slower with 1 thread. The results with 16 threads are the same.

- AMD Ryzen 9 5950X (16 cores, 32 logical), without other load, with the `powersave` governor. Linux, gcc 15, `-O2 -DNDEBUG`.
- One execution at a time, in random order, 150 ms each after a warm up of 60 ms (200 ms for the latencies). Up to 32 threads
  every thread is bound to a logical core.
- The program checks that every element is consumed exactly once: this was true in all the executions reported here. The
  first executions of the reentrant operations of the blocking queue lost some elements, and this is how the bug 13 of
  [thread_safety_fixes.md](thread_safety_fixes.md) was found.
- The code has the fixes of that document up to the bug 12. The fix of the bug 13 doesn't change the throughput.
- The elements are 8 bytes, unless specified, and the pages have the default size.

Limits: this is a single machine, and the results on other CPUs, compilers and operating systems may be different. Other
page sizes have not been measured, nor `lf_heter_queue` with only one of the two cardinalities single.

To repeat a measure:

```
cmake -S bench -B build_bench -DCMAKE_BUILD_TYPE=Release
cmake --build build_bench --target queue_contention_bench
build_bench/queue_contention_bench lf pairs -threads:16 -pin
```

With CMake 4 add `-DCMAKE_POLICY_VERSION_MINIMUM=3.5` to the first command.

The comment at the beginning of the source file describes the queues, the workloads and the options.
