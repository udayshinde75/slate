# 5. Concurrency and synchronisation

Several threads, one memory. **Before this:** [memory](04_memory_and_object_lifetime.md). For locks between *transactions* see [chapter 12](12_transactions_and_locking.md).

## 5.1 The problem

```cpp
int n = 0;                     // two threads do this a million times each
++n;                           // result: anything between 2 and 2,000,000
```

`++n` is three steps: read, add, write. If both read 5, both write 6.

**Data race,** exactly: two threads access the same place, at least one writes, at least one is not atomic, and no order between them is established. That is *undefined behaviour*. Not "one of the two values"; undefined.

**Race condition** is something else: the result depends on the order, though each access is protected. The page that came into memory twice (section 5.4) was one. ThreadSanitizer finds the first kind, never the second.

## 5.2 Mutex

Only one thread at a time.

```cpp
std::lock_guard lock(latch_);
++n;
```

Uncontended some 10 to 20 ns. If somebody has to wait, the kernel puts them to sleep, which costs microseconds.

**A mutex protects data, not code.** Beside each mutex should stand what it protects. In Slate it does; for instance in [`BufferPoolShard`](../../src/buffer/buffer_pool_manager.h#L74).

**`std::shared_mutex`:** many readers or one writer. Sounds always better, and is not: even a reader must *write*, namely the number of readers. For very short sections an ordinary mutex is faster. Slate uses it for the contents of pages, where one really reads for a while.

**Never twice.** A thread that takes the same `std::mutex` again waits for itself. With `shared_mutex` even *reading* twice is forbidden:

| Thread 1 | Thread 2 |
|---|---|
| read latch on page 5 | |
| | wants to write: waits |
| read latch on page 5 again: waits *behind the writer* | |

Both for ever. It happened in Slate (commit `8cd2c05`): a scan followed a moved row, which had moved back to the same page. It needs a writer in a gap of nanoseconds; a test with a tiny pool and many connections found it.

## 5.3 Condition variable

"Wait until something is true."

```cpp
std::unique_lock lock(latch_);
load_cv_.wait(lock, [&] { return frame->state != FrameState::kLoading; });
```

`wait` releases the mutex, sleeps, takes it again on waking, *and tests anew*. The test is not optional: there are wake-ups without a reason, and somebody else may have been quicker.

**Lost wake-up.** One tests the condition: false. Before one sleeps, the other makes it true and calls. The call is lost, and one sleeps for ever. The cure: whoever changes the condition must hold the *same* mutex. [`LockManager::DetectAndBreakOnce`](../../src/concurrency/lock_manager.cpp#L326) therefore takes each queue's mutex for a moment before calling.

## 5.4 Do not hold a mutex during I/O

A disk access takes 100,000 ns; the mutex is meant for 50. So one releases it. And then:

> **After releasing a lock, everything you knew is a guess.**

Pattern: *look, release, do slow things, take again, **look again**.* The missing last step was commit `b9ea0f2`; [chapter 7](07_buffer_pool.md) shows it step by step.

## 5.5 Deadlock between latches

Thread 1 holds A and wants B, thread 2 the other way round. For *locks* there is a detector. For latches there is not, as that would cost more than the latch. They must be excluded by construction: **everybody takes them in the same order.**

Slate's order: connection → structure latch → page → shard → log.

**And never wait for a transaction's lock while holding a latch.** The lock may last minutes, and its owner may need just this latch to finish.

The design wanted a check in debug builds that notes the order of latches. It was not built. ThreadSanitizer checks some of it.

## 5.6 Atomics

`std::atomic<int> n; ++n;` is one indivisible step, without a mutex. 2 ns alone; some 40 ns when four threads quarrel about it ([section 4.7](04_memory_and_object_lifetime.md)).

**Atomic is not enough** if two things belong together. `if (pins == 0) Evict();` with an atomic `pins` is still wrong: between the two, someone may pin.

**Compare and exchange:** "if it is still 5, make it 6, and tell me whether it was":

```cpp
txn_id_t expected = mine;
if (slot.compare_exchange_strong(expected, kNoTxn)) { … I took it back … }
else                                               { … somebody was quicker … }
```

The basis of all lock-free algorithms. [`LockManager::TryShareWithoutQueue`](../../src/concurrency/lock_manager.cpp#L47) uses it to decide who was first: reader or writer. Exactly one can win.

## 5.7 Memory order

The hard part. **Processors and compilers reorder memory accesses.** Within one thread you never notice. Another thread may.

```cpp
data = 42;                                  // thread 1
ready.store(true, std::memory_order_relaxed);

if (ready.load(std::memory_order_relaxed))  // thread 2
  Use(data);                                // may see the old data!
```

| Order | Promises | Use |
|---|---|---|
| `relaxed` | this access is indivisible, nothing more | counters |
| `release` (writing) | everything *before* it is visible to whoever reads this value with acquire | "ready" |
| `acquire` (reading) | sees everything before that release | "is it ready?" |
| `acq_rel` | both, for read-modify-write | taking a place |
| `seq_cst` | in addition: **one** order of all such accesses, the same for all | write, then look |

**Release and acquire** are the usual pair: a parcel and its delivery note. Slate uses them in [`Engine::failure`](../../src/engine/engine.cpp#L197): the message is written first, then a flag with release; whoever sees the flag also sees the message.

**A mutex contains both:** `unlock` is a release, `lock` an acquire. That is why data under a mutex needs no atomics.

**x86 and ARM.** x86 reorders only one thing: a *later read* before an *earlier write* to another place. ARM reorders nearly everything. A program with an order missing can work for years on x86 and fail on a Mac.

## 5.8 Write, then look: Dekker's pattern

Three places in Slate use the same trick: unpinned reads, reader slots of the lock manager, and stopping such reads.

> Two parties. Each *announces* itself, then *looks* whether the other has. **At least one must see the other.**

```cpp
// reader                                       // writer
mark.store(frame);                              readable_as.store(nothing);
if (readable_as.load() == page) read();         while (mark.load() == frame) wait();
```

**All orders of the four steps** (R1 mark, R2 look; W1 forbid, W2 look):

| Order | Reader sees | Writer sees | Result |
|---|---|---|---|
| R1 R2 W1 W2 | allowed: reads | the mark: waits | right |
| R1 W1 R2 W2 | forbidden: gives up | the mark: waits a moment | right |
| R1 W1 W2 R2 | forbidden | the mark | right |
| W1 R1 R2 W2 | forbidden | the mark | right |
| W1 R1 W2 R2 | forbidden | the mark | right |
| W1 W2 R1 R2 | forbidden | nothing: goes ahead | right |

There is no row in which both go ahead. *If the steps happen in some order.* That is just what weaker memory orders do not promise: R2 is a read after a write to another place, and may overtake it.

**An experiment.** Two threads, each writes its own flag and reads the other's; 400,000 rounds on an Apple M2:

| Order used | Rounds in which *neither* saw the other |
|---|---|
| `relaxed` | 9 |
| `release` / `acquire` | **5** |
| `seq_cst` | 0 |

Five in 400,000. With release and acquire, everybody's first idea, Slate would read a page about once in 80,000 times while it is being overwritten, *under a collision that must itself be rare*. No test would ever find this reliably; one must be able to reason about it.

That is why [`BufferPoolManager::TryReadUnpinned`](../../src/buffer/buffer_pool_manager.h#L133) uses `seq_cst` in exactly these four places, and weaker orders elsewhere. The last step, removing the mark, needs only `release`: it says "what I read, I have finished reading".

## 5.9 Lock-free: when?

*Lock-free* means that whatever one thread does, some thread makes progress. Popular, difficult, and rarely necessary. Slate does it where a **measurement** showed that a mutex was the obstacle: page reads at the root of the tree, the shared lock on the catalog, looking up in the catalog.

**The difficulty is not changing but freeing.** Somebody may still be reading what I delete. Solutions: *hazard pointers* (Slate's marks), *epochs*, or *never freeing* (the lock manager's table entries: 4 KiB per table, kept until the end).

## 5.10 The threads in Slate

| Thread | Waits by | Ends by |
|---|---|---|
| `LogManager::WriterLoop` | condition variable with a stop token | `Close`: write first, then stop |
| `DeadlockDetector` | sleeps 100 ms | stop token; up to 100 ms at closing |

`std::jthread` (C++20) asks for the end in its destructor and waits. A forgotten `std::thread` would end the program.

**A trap when closing.** If the writer thread is stopped *before* the last records are written, `FlushAll` might wait for somebody who no longer exists. ADR-0004 describes the search for it: four rounds of thinking gave three wrong diagnoses; printing five numbers at the right place gave the answer in one run.

## 5.11 How to test this

| Means | Finds | Does not find |
|---|---|---|
| Many threads, random work, a model for comparison | gross mistakes | rare orders |
| **Hooks that stop a thread at a certain place** | exactly the order you thought of | the one you did not |
| ThreadSanitizer | data races on paths executed | wrong logic; only partly `seq_cst` fences |
| Tiny resources: 8 frames, 2 pages | collisions a thousand times as often | |
| A model checker (Relacy, CDSChecker, TLA+) | all orders of a small model | mistakes in the translation |

Slate uses the first four. The test with 13 connections, a tiny pool and random kills found three defects in the version before.

**One thing must be admitted.** For the three places with Dekker's pattern there is no mechanical proof, only the argument above and tests. A model in a checker would be the right tool.

## 5.12 Common mistakes

1. *"`volatile` makes it thread-safe."* It has nothing to do with threads in C++.
2. *"It is only one `bool`."* Still a data race.
3. *"On my machine it runs."* Which machine?
4. *"More threads, more speed."* Two threads inserting into Slate's tree are no faster than one.
5. *"`seq_cst` everywhere to be safe."* Correct but slow; and it hides what you rely on.

## 5.13 Exercises

1. Write a queue with a mutex and two condition variables, full and empty. Why two?
2. Repeat the Dekker experiment. What does it show on x86? *(Relaxed and release/acquire can fail there too: it is the one thing that x86 reorders.)*
3. Take out the second look in `TryReadUnpinned`. Which test fails? How often?
4. Write the test for "a page twice in memory" with a hook, without looking at Slate's.

## 5.14 Questions

1. *Difference between a data race and a race condition?* Section 5.1.
2. *Why does `wait` need a mutex at all?* So that nothing happens between testing and sleeping.
3. *What does release/acquire not guarantee?* One common order of writes to *different* places: section 5.8.
4. *How would you find a deadlock in production?* Get a stack of every thread (`lldb -p`, `thread backtrace all`) and see who waits where; then find the owners.
