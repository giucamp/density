# Thread-safety bugs found and fixed

This document explains a set of bugs found during a deep inspection of the headers in
`include/density`, and the fixes applied for them. The first three are concurrency bugs
in the lock-free machinery; the others are ordinary C++ bugs that were found along the
way. Each one was reproduced with a dedicated stress program or sanitizer run before
being fixed, and verified again after the fix.

To follow the concurrency bugs you only need the mental model in the next section.

---

## Background: how the concurrent queues work

All the queues in density store their elements in fixed-size, fixed-alignment **memory
pages** (64 KiB by default) obtained from a shared page allocator. Inside a page,
elements are laid out linearly, each one preceded by a small **control block** whose
only field, `m_next`, points to the next control block. Since control blocks are
aligned to at least 64 bytes, the low bits of `m_next` are always zero, and the queue
uses them as **flags**:

| flag | meaning |
|---|---|
| `LfQueue_Busy` (1) | a producer or consumer is currently working on this element |
| `LfQueue_Dead` (2) | the element is gone (consumed, canceled, or padding); skip it |
| `LfQueue_External` (4) | the element lives in a separate heap block |
| `LfQueue_InvalidNextPage` (8) | this is the last block of a page and no next page is linked yet |

A value of **zero** in `m_next` means "end of the queue": the block after the last
allocated one. Producers advance an atomic **tail** pointer to claim space; consumers
advance an atomic **head** pointer over dead blocks, and *consume* an element by
compare-and-swapping the `Busy` flag into its `m_next`.

Two more mechanisms matter here:

- **Zeroed pages.** The multiple-producer tails need newly linked pages to be entirely
  zero, because "m_next == 0" is what stops both consumers and helper producers from
  running into uninitialized memory. The page allocator therefore keeps **two pools of
  free pages**: one of *zeroed* pages and one of *non-zeroed* pages, and the queue asks
  for the kind it needs (`allocate_page_zeroed()` vs `allocate_page()`).

- **Pinning.** A consumer may hold a pointer into a page that another consumer is about
  to deallocate. To make this safe, every page ends with a footer containing an atomic
  **pin count**. A thread *pins* a page (increments the count) before reading it, and
  the allocator refuses to *recycle* a page whose pin count is not zero. Deallocating a
  pinned page is allowed — the page just sits in the free-page stack until the last pin
  goes away. After pinning, a thread must *re-validate* that the page is still the one
  it thinks it is (for example by re-reading the head pointer), because the pin may
  have arrived "too late", after the page was already recycled.

With that, the bugs.

---

## Bug 1 — the default `lf_heter_queue` leaked every page it retired

**Severity: high. Affected: `lf_heter_queue` with multiple producers and sequential
consistency — which is the default configuration.**

### The problem

The sequentially-consistent multiple-producer tail allocates its pages **only from the
zeroed pool** (`create_page()` calls `allocate_page_zeroed()`), because its "help"
protocol relies on virgin blocks reading zero.

But the consume side had `s_deallocate_zeroed_pages = false`, which told the head
layer two things:

1. do **not** zero blocks while consuming them, and
2. when a page is fully consumed, return it with `deallocate_page()` — i.e. into the
   **non-zeroed pool**.

The page allocator never moves pages between the two pools and never re-zeroes a
non-zeroed page to satisfy a zeroed request. So the pages flowed one way:

```
 zeroed pool ──▶ queue ──▶ (consumed, now dirty) ──▶ non-zeroed pool ──▶ nowhere
      ▲
      └── every new page came from fresh memory requested from the system
```

A program that uses only this queue (the default lock-free queue!) never reuses a
single page. Every ~1000 small elements pushed and consumed costs one 64 KiB page,
forever.

### How it showed up

A single-threaded loop doing 4 million `push(int)` + consume cycles grew the process
from 3.7 MB to **254 MB** (about 64 bytes leaked per element). A 10-second
multithreaded stress reached 1.5 GB. The relaxed-consistency variant, the
single-producer variants and `sp_heter_queue` were all flat — only the default
configuration leaked, because it is the only one with this pool mismatch.

### The fix

> **Superseded.** This fix stopped the leak, but it introduced a race with the producers that help
> each other: see bug 7 for the race and for the current solution.

`s_deallocate_zeroed_pages` is now `true` for this tail
(`lf_queue_tail_multiple_seq_cst.h`). The head zeroes each block as it consumes it and
returns pages with `deallocate_page_zeroed()`, so they go back into the pool the tail
allocates from. This is exactly the protocol the relaxed-consistency tail already used,
so no new code path was invented. The cost is a small `memset` per consumed element —
the price the relaxed queue was already paying — and the measured growth for the same
4M-element loop dropped from +250 MB to +324 kB (one-time warm-up).

---

## Bug 2 — consumers could see an "empty" queue while committed elements were present

**Severity: high for correctness. Affected: every queue with multiple consumers —
`lf_heter_queue` (both consistency models) and `sp_heter_queue`.**

### The problem

This is a classic *check-then-act* race, hidden at the very start of the consumer
iteration (`lf_queue_head_multiple.h`, `Consume::begin_iteration`). The code did,
in order:

```cpp
head = m_head.load();         // (1) where does the queue begin?
pin head's page;              // (2) make sure the page can't be recycled
head = m_head.load();         // (3) re-validate: still the same page? good.
m_next = head->m_next.load(); // (4) read the first control block
if (m_next == 0) → "the queue is empty"
```

Step (3) is the standard pin-and-revalidate dance and it is correct — but there is a
gap **between (3) and (4)**. Recall what another consumer does when it advances the
head past a consumed (dead) block B:

```cpp
m_head.compare_exchange(B, next);   // (a) move the head forward…
B->m_next.store(0);                 // (b) …then zero the old block
```

Now interleave the two threads:

| our consumer | another consumer |
|---|---|
| (3) re-reads `m_head` → still B ✓ | |
| | (a) advances `m_head` from B to `next` |
| | (b) zeroes `B->m_next` |
| (4) reads `B->m_next` → **0** | |
| concludes: *queue is empty* | |

But the queue is not empty — the elements are right behind the new head. The zero we
read does not mean "end of queue"; it means "this block was consumed a microsecond
ago". The same hole existed for in-page steps in `move_next` (the page-crossing step
already had a re-check; the in-page step did not).

Note that no amount of `seq_cst` fixes this: it is not a memory-ordering bug, it is a
time-of-check/time-of-use bug. Both reads are individually correct and current; the
state simply changed between them.

### How it showed up

An observer thread hammering `empty()` while producers kept ≥5000 committed elements
in the queue (so any "empty" answer is provably wrong) measured:

- sequentially-consistent queue: ~150 false "empty" answers per 20 s run — a direct
  violation of the documented total ordering;
- relaxed queue: **~1% of all calls** answered "empty" wrongly (there, every consumed
  block is zeroed, so the window exists at every block, not only at page boundaries);
- `sp_heter_queue`: same race, same head code.

`try_consume()` uses the same iteration, so the common shutdown idiom *"drain until
try_consume fails"* could exit while work was still queued.

### The fix

The key insight: **a block can only be zeroed after `m_head` has been advanced past
it** — that is what the (a)-then-(b) order above guarantees. So a zero is trustworthy
exactly when the head has *not* moved:

- `begin_iteration` now re-reads `m_head` after reading a zero. The pinned page cannot
  be recycled under us, so if `m_head` still equals the block we read, the zero is a
  genuine end-of-queue; if `m_head` moved, we restart from the new head.
- `move_next` records the head value the iteration started from (`m_begin_head`).
  Every block an iteration visits is at or after that position, so if any of them got
  zeroed meanwhile, `m_head` must have advanced past `m_begin_head`. On reading a
  zero, the consumer restarts **iff `m_head != m_begin_head`**. This both detects
  every concurrent zeroing and guarantees termination: when the head has not moved,
  nothing we saw can have been zeroed, the zero is genuine, and we stop — no retry
  loop is possible without real global progress.

The extra cost is one comparison on the path that was about to report "empty" (a cold
path), nothing on the hot path. After the fix the same observer ran 111 million
certified checks across all three queue types with **zero** wrong answers, and a
sum/count invariant test (3 producers, 4 consumers, 3M elements) confirmed every
element is still consumed exactly once.

---

## Bug 3 — the deferred-unpin list corrupted the free-page stack

**Severity: high (memory corruption). Affected: the public
`basic_default_allocator::unpin_page(progress_guarantee, …)` API; the queues
themselves never reached this path.**

### The problem

This one is about **intrusive linked lists sharing a link field**.

Every page footer has a single pointer, `m_next_page`, used to link the page into a
free-page stack when it is deallocated. Remember that deallocating a *pinned* page is
legal: the page then sits in the free stack, linked through `m_next_page`, until the
pin count drops to zero.

The wait-free flavor of `unpin_page` tried to decrement the pin count with a single
`compare_exchange`. Since a CAS can fail (contention, or spuriously), and "wait-free"
forbids retrying in a loop, the code deferred the decrement: it pushed the footer onto
a **thread-local "pages to unpin later" list** — which was *also* linked through
`m_next_page`:

```cpp
if (!pin_count.compare_exchange_weak(v, v - 1))
    m_pages_to_unpin.push(footer);     // writes footer->m_next_page !
```

One pointer field, two owners. If the page was in a free stack at that moment (the
caller held a pin, so the page may well have been deallocated), that `push` overwrote
the free-stack link:

- the free stack gets truncated or spliced into a thread-local list → pages silently
  leak, foreign nodes appear in the shared stack;
- the thread's later "process pending unpins" walk follows `m_next_page` into the free
  stack and decrements pin counts of pages it never pinned → the unsigned count wraps
  from 0 to 2⁶⁴−1 and that page can never be recycled again;
- two threads can even defer an unpin of the *same* page, linking one footer into two
  lists at once.

ThreadSanitizer confirmed all of this on a small program that uses only the public,
documented API (`try_pin_page`/`unpin_page` with `progress_wait_free` plus
`deallocate_page`): races between the pending-list push, the free-stack push, and
another thread's pending-list walk, all on the same footer word.

### The fix

The deferral machinery is deleted. `unpin_page` now always performs a single
`fetch_sub(1)`:

- a `fetch_sub` **cannot fail**, so there is nothing to defer — unlike a pin, an unpin
  can never be canceled or postponed, it must happen;
- on x86 (`lock xadd`) it is genuinely wait-free; on LL/SC architectures it is
  lock-free — which is exactly the guarantee the library already documents for page
  pinning (see the note in `lf_heter_queue`: wait-free operations bail out *before*
  pinning precisely because pinning is lock-free, not wait-free).

As a bonus, every pin/unpin/allocate/deallocate call lost the "any pending unpins?"
branch it used to execute first. The TSan reproducer now runs with zero reports.

---

## Bug 4 — `builtin_optional` was broken in four ways

**Severity: user-facing, non-concurrent. Affected: `density::optional`, the return
type of `function_queue::try_consume` for non-void signatures.**

`builtin_optional` (in `density_config.h`) had bugs that survived because templates
are only checked when instantiated, and the test suite never instantiated these
members:

1. **Copy assignment did not compile.** It did
   `swap(*this, builtin_optional(i_source))`, trying to bind a *temporary* to the
   non-const reference parameter of `swap`. The first user to write `a = b;` got a
   compile error. It is now the classic copy-and-swap: construct a named copy, swap
   with it.

2. **Both assignment operators had no `return *this;`.** Falling off the end of a
   function that returns a reference is undefined behavior — not a theoretical one: a
   `-O1` build of `b = std::move(a)` crashed with a segfault in our smoke test. The
   returns were added.

3. **`swap` leaked.** When swapping an engaged optional with an empty one, it
   move-constructed the value into the empty side but never destroyed the moved-from
   object on the other side — whose flag now said "empty", so its destructor never ran
   either. For a `TYPE` owning resources, that is a leak per swap. The moved-from
   object is now destroyed explicitly.

4. **The converting constructor was greedy, and `operator->` was const-broken.**
   `template <typename OTHER_TYPE> builtin_optional(OTHER_TYPE&&)` is a better match
   than the copy constructor for a *non-const lvalue*, so `builtin_optional b(a);`
   tried to construct `TYPE` from an optional and failed to compile; it is now
   constrained with `enable_if` to reject `builtin_optional` itself. And
   `TYPE * operator->() const` returned a non-const pointer from a const member — the
   const overload of the internal accessor returns `const TYPE *`, so this could never
   compile when used; there is now a proper const/non-const pair.

---

## Bug 5 — the flag bits were not actually reserved

**Severity: latent (harmless with default configuration).**

The low bits of `m_next` can hold flags only if every control block is aligned to more
than `LfQueue_AllFlags` (15) — i.e. to at least 16. The alignment constant was meant to
enforce that:

```cpp
s_alloc_granularity = max(destructive_interference_size, ...alignments...,
                          size_log2(LfQueue_AllFlags + 1));   // == 4 (!)
```

`size_log2(16)` is **4**, not 16 — the term contributed nothing. It only works today
because `destructive_interference_size` is 64. But that constant is documented as a
user-tunable configuration value; setting it below 16 (say, 8 for a small embedded
target) would silently make `LfQueue_InvalidNextPage` (8) collide with a real address
bit, corrupting every pointer with that bit set. The single-threaded `heter_queue`
already used the correct expression (`Queue_AllFlags + 1`).

The term is now `LfQueue_AllFlags + 1`, and a `static_assert` guarantees the invariant
regardless of future configuration changes.

---

## Bug 6 — a throwing singleton constructor hung every other thread

**Severity: low (needs an out-of-memory during startup).**

`SingletonPtr` guards the lazily-built global allocator state with a hand-rolled
ref-count protocol: 0 = not built, 1 = *being built* (everyone else spin-waits),
≥2 = built. If the singleton's constructor threw (the global state allocates memory,
so it can), the count was left at 1 forever: the exception propagated, and every other
thread spun for eternity on "another thread is constructing, yield and retry".

The construction is now wrapped in try/catch; on failure the count is restored to 0
before rethrowing, so another thread can retry the construction.

---

## Bug 7 — a late helper could write in a consumed block (regression of the fix of bug 1)

**Severity: high (memory corruption). Affected: `lf_heter_queue` with multiple producers and
sequential consistency — the default configuration.**

### The problem

A put on this tail has two steps: move `m_tail` to a *transient* value, then write `m_next` in the new
block. If another producer finds a transient tail it helps: it pins the page, checks that the tail has not
changed, and does `compare_exchange(m_next, 0 → next | Busy)`. The expected value zero means "the block is
virgin". With the fix of bug 1 zero could also mean "consumed":

| helper | other threads |
|---|---|
| pins the page, the tail is still transient ✓ | |
| | the owner of the block completes the put |
| | a consumer consumes the element and **zeroes the block** |
| `compare_exchange(m_next, 0 → next \| Busy)` succeeds | |

The dead block is now dirty, and its page goes in the pool of the *zeroed* pages. Whoever gets it (this
queue, another queue, or a user of `allocate_page_zeroed`) finds garbage: a consumer that reaches the dirty
block before its new owner has written `m_next` follows a stale pointer.

### How it showed up

An allocator that checks the pages returned by `allocate_page_zeroed` found dirty pages in every run with
more than one producer, from a few to tens of thousands in 5 seconds. In about half of the runs
ThreadSanitizer reports the consequence: a consumer that, in `move_next`, reads as a control block the
memory in which a producer is constructing an element.

### The fix

`s_deallocate_zeroed_pages` is again `false` for this tail, so a consumed block never returns to zero.
The leak of bug 1 is solved on the other side: `create_page` allocates and deallocates non-zeroed pages, and
zeroes them itself. At that point the page is not pinned, so there can't be any helper. The page is zeroed
once by the producer rather than block by block by the consumers.

The fixes from bug 7 to bug 10, measured together, don't change the throughput (within a few percent) up to one thread per
core. With 96 threads on 32 logical cores the throughput is about 20% lower. The cause has not been investigated.

---

## Bug 8 — every multiple-producer queue leaked a page when destroyed

**Severity: medium.** The destructor returned the last page with `deallocate_page`, but the page came from
the pool of the zeroed pages. It is the pool mismatch of bug 1, once per queue: 4000 queues created and
destroyed one after the other leaked 256 MB. The relaxed tail now zeroes the end control block (the only one
that the head leaves non-zero) and uses `deallocate_page_zeroed`. The other tail doesn't use zeroed pages
anymore (bug 7).

---

## Bug 9 — a suspended producer could block the lock-free puts of the others

**Severity: medium (progress guarantee).** To switch page a producer links the new page to the end control
block, and then moves `m_tail`. If it is suspended between the two steps, the other producers complete the
switch reading the link. But the consumers zero the end control block when they leave the page: after that
the link is lost, and the other producers spin until the first one resumes, even with `progress_lock_free`.
Now the consumers complete the switch (`complete_page_switch`) before zeroing the link.

---

## Bug 10 — ABA problem in the check of bug 2

**Severity: low (needs a thread suspended for a whole recycle of a page).** A consumer trusts a zero only if
`m_head` is still equal to `m_begin_head`. But when the iteration moved to another page, the first page was
unpinned: it could be recycled, and `m_head` could advance and then return to the same address. In this case
a queue that always contained a committed element was reported as empty. The page in which the iteration
begins is now pinned until the iteration ends (`m_begin_pin`).

---

## Bug 11 — an element could be consumed before an older one

**Severity: medium (the FIFO order was not respected). Affected: `lf_heter_queue` and `sp_heter_queue`, with any
cardinality.**

### The problem

The consumers skip the elements that are still being produced, otherwise a suspended producer would block
them. But a skipped element may be committed soon after:

| consumer | producer |
|---|---|
| finds A busy, skips it | |
| | commits A |
| | puts B |
| finds B, and consumes it before A | |

### How it showed up

With plain `push` up to about 100 elements per million were consumed out of order, even with a single producer
and a single consumer.

### The fix

The consumer remembers the elements it has skipped because they were still being produced. When it finds a
consumable element it reads them again. If one of them has been committed in the meanwhile, the consumer moves back
to it, and checks again the ones before it. Otherwise it consumes the element it has found. This is lock-free: the
consumer moves back only if another thread has committed an element.

Some details:

- An element that another thread is consuming does not have to be read again. To distinguish it from an
  element that is being produced, the consumers now set `LfQueue_Consuming`, that is `LfQueue_Busy` and
  `LfQueue_InvalidNextPage` (the latter had no meaning on an element).
- If the consumer reaches the end of the queue the consume just fails, with no other check.
- The skipped elements are read again, so their pages must remain pinned.
- The consumer remembers up to 64 skipped elements (`LfQueue_SkippedPuts`). If they are more, with multiple consumers it
  continues with a list of 1024, in a separate function (`start_consume_many_skipped`).
- If this is not enough either, the consumer does not consume the element it has found: it goes on, remembering up to 64
  consumable elements, and then iterates again from the beginning of the queue. The new iteration has read all the
  elements before a known one after that was found consumable, so it can consume it. If another consumer takes it, it
  tries the next known one. If instead it finds a consumable element that is not known, it can't go past it, so it
  collects the known elements again. A single consumer does this directly after 64 elements, and it has to remember
  only one consumable element, because nobody can take it.
- If a consume is *canceled*, its element is consumable again, but the consumers that are iterating in the
  meanwhile may have already skipped it. This can't be avoided without a version number in the control block.

This is done only if the queue is sequential consistent (`s_ordered_consume`). With `consistency_relaxed` the
consumers behave as before. `sp_heter_queue` is always sequential consistent.

### How it was verified

The algorithm was checked with a small model checker that explores all the interleavings of random programs (up
to 4 threads and 6 elements) and compares the results with those of a linearizable queue: no violation, while
the old algorithm and some wrong variants (for example not checking again after having moved back) are detected. The
programs with canceled consumes were checked against the weaker guarantee described above. Then a stress
program recorded when every put and consume began and ended, and checked the order between all the threads, also
with the capacity of the array reduced to 1 and 2.

### Cost

On a machine with 32 logical cores the throughput with 16 or more threads is the same as before this fix, within the noise,
even with a producer always suspended in the middle of a put. With one or two threads it depends on the code generated by
the compiler. These are millions of elements per second, for the default `lf_heter_queue`:

| Compiler | 1 thread, before | 1 thread, now | 1 producer + 1 consumer, before | 1 producer + 1 consumer, now |
|---|---|---|---|---|
| gcc 15, `-O2` | 30.2 | 27.9 | 58.1 | 55.2 |
| gcc 15, `-O3` | 40.7 | 38.3 | 65.7 | 61.7 |
| clang 21, `-O2` | 32.1 | 35.5 | 35.6 | 58.8 |

The critical case is a queue with more than 64 puts in progress at the same time. The generic tests do this on purpose, with 64
threads that keep many puts open. In the tests with exceptions the queue also gets very long, because the elements of the
failed puts can't be removed while an older put is in progress, so a second iteration is expensive. In the first version of
this fix a second iteration was needed for every consume after 64 skipped elements, and the queue got even longer: the
generic tests of `lf_heter_queue` with the default size needed more than 40 GB. Now the times (in seconds) are similar to the
ones before the fix:

| Test | Elements | Before | Now |
|---|---|---|---|
| `sp_heter_queue`, first generic test | 2000 | 2.2 (1.4 - 8.2) | 1.6 (1.2 - 7.4) |
| `sp_heter_queue`, all the generic tests | 1000 | 99 | 95 |
| `lf_heter_queue`, sequential, multiple producers and consumers | 500 | 14.3 (10.9 - 21.6) | 19.6 (17.1 - 24.0) |
| `lf_heter_queue`, sequential, multiple producers and consumers | 2000 | 120 - 161 (20 GB) | 176 (26 GB) |
| `lf_heter_queue`, sequential, multiple producers, single consumer | 500 | 4.3 | 4.4 |
| `lf_heter_queue`, sequential, single producer, multiple consumers | 500 | 11.6 | 12.1 |

With the default 2000 elements the whole group `sp_queue` needs more than 40 GB on this machine even without this fix.
`-queue_tests_cardinality:300` makes it complete in less than a minute.

Note that `-only:lf_queue` alone does not run the generic tests of `lf_heter_queue`. They must be selected with all
their names, for example `-only:lf_queue,seq_cnst,relaxed,page_def,page_256,mult-mult,mult-sing,sing-mult,sing-sing`.
Add `waiting` to repeat the `mult-mult` tests with `waiting_enabled`.

---

## Bug 12 — a consumer could get an element of another queue

**Severity: high (memory corruption). Affected: `lf_heter_queue` and `sp_heter_queue` with multiple consumers.**

### The problem

To move to the next page a consumer pins it, and then has to check that it has not been recycled before the pin.
It read again the pointer to the next page: if it had not been zeroed, the next page was supposed to be
still in use. But the consumer that retires a page first moves `m_head` to the next one, and *then* zeroes the
pointer:

| consumer 1 | consumer 2 | other threads |
|---|---|---|
| reads the pointer to the page P2 | | |
| | moves `m_head` to P2 | |
| | | consume all the elements of P2, and deallocate it |
| | | another queue allocates P2 |
| pins P2, the pointer is not zero ✓ | | |
| iterates on P2, that is in another queue | | |
| | zeroes the pointer to P2 | |

The pages are shared by all the queues with the same page size, so consumer 1 could consume an element of another
queue, of any type.

### How it showed up

ThreadSanitizer reported a race between a consumer and the producer that was initializing the page. Then an
instrumented header, that suspends the consumer 2, reproduced a consume that gets an element of another queue. With
64 threads on 4 queues, with small pages, it also happened without instrumentation in the builds with
ThreadSanitizer, a few times per million of elements.

### The fix

After pinning the next page, `move_next` checks that `m_head` is still in the current page, in the page in which
the iteration began, or in the next page. The first two are pinned, so `m_head` can't have passed through the next
page. Otherwise the iteration restarts from `m_head`.

---

## Bug 13 — `conc_heter_queue` was accessed without its mutex

**Severity: high (memory corruption, deadlock). Affected: `conc_heter_queue`, and the reentrant consumes of
`conc_function_queue`.**

### The problem

Every access to the inner queue must be done with the mutex locked, but some functions of the operations didn't:

- `try_start_reentrant_consume(reentrant_consume_operation &)`: when the consume had already been used with the same
  queue, the mutex was locked to cancel the previous operation, and unlocked before starting the new one. This is the
  normal way to use this overload, that exists to do many consecutive consumes with the same object.
- the same function, when the consume had been used with another queue, locked the mutexes of both the queues. Two
  threads switching between two queues in opposite directions could deadlock.
- the move assignments of `reentrant_consume_operation` and `reentrant_put_transaction` end the previous operation, if
  the target is not empty, but they didn't lock the mutex.
- the move assignment of `consume_operation` unlocked the mutex of the previous operation, and then ended it.

### How it showed up

`bench/queue_contention_bench.cpp` crashed, or lost some elements, with 4 or more threads doing reentrant consumes.
ThreadSanitizer reported the race in `heter_queue::start_consume_impl`. The move assignments were found by reading the
rest of the code. The generic tests never do a consume twice with the same `reentrant_consume_operation`.

### The fix

A reentrant consume used with another queue cancels the previous operation, and only then locks the mutex of the new
queue: two mutexes are never locked together. The start of the consume is always done with the mutex locked. The move
assignments end the previous operation with its mutex locked.

`test/tests/conc_heter_queue_regression_tests.cpp` detects each of these problems on the old code. For most of them it
locks the mutex, and checks that the function waits for it.

---

## Bug 14 — assigning to a consume that was not finished lost an element

**Severity: high (elements lost). Affected: `heter_queue` and `conc_heter_queue`, with both `consume_operation` and
`reentrant_consume_operation`.**

### The problem

A consume that is destroyed before `commit` is canceled: the element remains in the queue. The move assignment has to end
the operation of the target too, but it committed the operation instead of canceling it:

```cpp
auto consume = queue.try_start_consume(); // consume of the first element
consume = other_queue.try_start_consume(); // the first element was destroyed and removed from queue
```

The element was lost without any error. The lock-free and the spin-locking queues already canceled the operation.

### How it showed up

By comparing the move assignments of the four queues.

### The fix

The move assignment cancels the operation of the target, like the destructor does. This is now documented in all the
queues. `conc_heter_queue` does it with the mutex locked, and then wakes a thread that waits for an element, because the
element of the canceled operation can be consumed again.

`test/tests/common_queue_regression_tests.cpp` does the same checks on all the queues.

---

## Bug 15 — a huge raw block could be allocated in memory that didn't exist

**Severity: high (memory corruption), but only with absurd sizes. Affected: `raw_allocate` and `raw_allocate_copy` of the
put transactions.**

### The problem

- `heter_queue`, and so `conc_heter_queue`, add the size of the block to the address of the end of the queue, and then
  check if the result is in the same page. With a size near to the maximum of `size_t` the address overflowed, the block
  seemed to fit in the page, and the function returned a pointer to memory that was not allocated. The multiple-producer
  tail of `sp_heter_queue` had the same problem when it aligned the size.
- in all the queues `raw_allocate_copy` multiplied the number of elements by their size without checking the overflow. The
  block could be much smaller than the range to copy.

### The fix

The size computations saturate to the maximum of `size_t`, and a block bigger than a page is always requested to the
allocator, that fails with `std::bad_alloc` (or a null pointer, in the functions with `try_`). The puts of a type known at
compile time don't have any new check.

---

## Smaller fixes

- **`consume_operation::queue()`** of `sp_heter_queue`, and `reentrant_consume_operation::queue()` of `sp_heter_queue`
  and `conc_heter_queue`, returned a queue even if the consume was empty, while they are documented to return `nullptr`.

- **Huge alignments in 32-bit programs.** `lifo_object_stack::allocate`, and `raw_allocate` of the queues with a size of
  zero, aligned the address before checking if the block fits in the page. If the pointers have 32 bits and the alignment
  is 256 MiB or more, the address could wrap to zero, and the function returned a wrong pointer.

- **`conc_heter_queue` in Visual Studio 2017.** After it became able to wait, its default constructor was deleted by this
  compiler, because the constructor of `std::condition_variable` is not `noexcept`. No version was released with this bug.

- **`SingletonPtr::get()`** didn't compile: it returned a reference instead of a pointer. No one called it.

- **Uninitialized members** in the default constructors of the operations of `heter_queue`. They were never read, but the
  compilers gave a warning in the code of the user.

- **Overflow with huge raw blocks.** `raw_allocate(size, alignment)` with a size near to the maximum of
  `size_t` overflowed the computation of the size of the block: the multiple-producer queues returned a
  block much smaller than requested, and the single-producer ones never returned. It now fails like any
  other allocation that is too big.

- **`consume_operation::queue()`** of `lf_heter_queue` returned the queue even if the consume was empty, while it is documented
  to return `nullptr`. The same for `reentrant_consume_operation`.

- **Weak `compare_exchange` in the helper of the sequential consistent tail.** Its result is ignored, so a
  spurious failure (possible on ARM, not on x86) would have hidden the next elements to the consumers until
  the owner of the block completed the put. It is now strong.

- **`DENSITY_LIKELY` evaluated its argument twice.** It was defined as
  `(__builtin_expect((e), true), (e))` — the comma operator discards the hinted
  evaluation and evaluates `e` again (the second evaluation is the one the branch
  actually tests, so the hint was also inert). All current call sites were
  side-effect-free, but it was a footgun. It is now the standard
  `(__builtin_expect(!!(e), 1))`: one evaluation, working hint.

- **Integer overflow in `aligned_allocate` / `try_aligned_allocate`.** For
  over-aligned requests the functions compute `i_size + extra_size`; with an absurd
  `i_size` this wraps around, `operator new` succeeds with a tiny block, and the
  caller writes past it. The overflow is now detected (one compare on the cold,
  over-aligned path) and reported as `std::bad_alloc` / `nullptr`.

- **Function queues copied instead of moving the result.** The invoke-and-destroy
  thunks stored the callable's return value in `auto && ret` and then did
  `return ret;` — `ret` is an lvalue, so the result was *copied* out.
  It is now `return std::forward<RET_VAL>(ret);`, which moves for by-value signatures
  and leaves reference signatures untouched.

---

## A note on `enable_relaxed_atomics` (documentation change only)

All internal memory orders (`mem_relaxed`, `mem_acquire`, `mem_release`…) currently
map to `seq_cst` because `enable_relaxed_atomics` is `false`. Its comment used to say
the weaker orders were merely *untested* on weakly-ordered architectures. The
inspection showed they are **unsound as declared**, even in the abstract C++ memory
model (compiler reordering alone could break them on x86):

- every *pin-and-revalidate* handshake is a store→load pattern (Dekker-style): the pin
  increment must be globally visible before the validating load, and the deallocation
  side's zeroing/push must be visible before its pin-count check — that needs
  sequential consistency (or explicit fences), not `relaxed`/`acquire`;
- with `consistency_relaxed` the multiple-consumer head reads `m_next` with `mem_relaxed` in
  several places where an *acquire* is required to see the contents of a newly linked zeroed
  page (the single-consumer head gets this right);
- on MSVC, `raw_atomic_load` with `memory_order_relaxed` compiles to a plain
  non-volatile load with no compiler barrier, so a spin loop of relaxed loads can be
  hoisted into an infinite loop. In C++20 the raw atomics are now implemented with
  `std::atomic_ref`, that does not have this problem. In C++11, C++14 and C++17 nothing has changed.

The comment on the constant now says exactly this, so nobody flips the switch
expecting only "untested on ARM".

---

## How everything was verified

- **Smoke test** instantiating all queue types, plus the previously-broken
  `builtin_optional` operations.
- **Leak test:** 4M push/consume cycles per queue variant, watching RSS.
- **False-empty observer:** producers keep a provable surplus of committed elements
  while an observer hammers `empty()`; any "true" answer is a certified violation.
  111M checks across seq_cst / relaxed / sp after the fix: zero violations — including
  runs with an artificial delay injected into the exact race window.
- **Exactly-once invariant:** multi-producer/multi-consumer runs where the count and
  the sum of consumed payloads must match the produced ones exactly.
- **ThreadSanitizer** on the allocator pin/unpin reproducer: zero reports.
- **The project's own test suite**, built with `DENSITY_DEBUG` and
  `DENSITY_DEBUG_INTERNAL` (all internal assertions active): passes.
