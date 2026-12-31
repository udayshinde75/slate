# 4. Memory and object lifetime

Who owns what, and until when. **Before this:** [C++ foundations](03_cpp_foundations.md).

## 4.1 Stack and heap

| | Stack | Heap |
|---|---|---|
| Allocating | move a pointer, < 1 ns | search, ~20–50 ns |
| Freed | at the end of the function, by itself | when somebody does it |
| Size | 8 MiB for the main thread, 512 KiB for others on macOS | as much as there is |
| Too much | the process dies | `bad_alloc`, or the process dies |

The line on size matters for a database: *the user* determines the recursion depth, by nested SQL. [`StackIsLow`](../../src/common/stack_guard.cpp#L49) looks at what is left.

## 4.2 RAII

**The problem.** Every `lock` needs an `unlock`, every `open` a `close`, on *every* path out of the function, also on those that return early.

**The idea.** An object takes the resource in its constructor and returns it in its destructor. The compiler calls the destructor at the end of the scope, however it ends. The name, *resource acquisition is initialisation*, is unfortunate; "release in the destructor" would say more.

```cpp
{
  SLATE_ASSIGN_OR_RETURN(auto guard, pool->FetchPageRead(page, AccessType::kLookup));
  if (Wrong(guard.data())) return Status::Corruption("…");   // released here
  …
}                                                              // or here
```

| Resource | Owner in Slate |
|---|---|
| Memory | `std::unique_ptr`, `std::vector` |
| File | [`FileHandle`](../../src/storage/disk/file_handle.h#L52) |
| Pin | [`PageGuard`](../../src/buffer/page_guard.h#L26) |
| Pin and latch | [`ReadPageGuard`](../../src/buffer/page_guard.h#L78), [`WritePageGuard`](../../src/buffer/page_guard.h#L115) |
| Mutex | `std::lock_guard`, `std::unique_lock` |
| Thread | `std::jthread`: asks it to stop and waits |
| An unfinished split | [`StructureChange`](../../src/index/b_plus_tree.cpp#L120): new pages are given back unless installed |

The last one shows that RAII goes further than memory: "undo unless finished" is a resource too.

**What does not fit: errors when releasing.** A destructor cannot return anything. `Database::~Database` closes, and if the last write fails nobody hears of it. So there is also `Close()`, which returns a `Status`. Whoever wants to know calls it.

## 4.3 Who owns whom

```mermaid
flowchart TD
  DB["Database"] == owns ==> Eng["Engine"]
  DB == owns ==> LM["LockManager"]
  DB == owns ==> TM["TransactionManager"]
  Eng == owns ==> Disk["DiskManager"]
  Eng == owns ==> Log["LogManager"]
  Eng == owns ==> Pool["BufferPoolManager"]
  Eng == owns ==> Cat["Catalog"]
  TM == owns ==> Txn["Transaction"]
  You["Your program"] == owns ==> DB
  You == owns ==> Conn["Connection"]
  Pool -. uses .-> Disk
  Pool -. uses .-> Log
  Cat -. uses .-> Pool
  TM -. uses .-> Log
  TM -. uses .-> LM
  Conn -. uses .-> DB
  Conn -. uses .-> Txn
```

A thick arrow is a `std::unique_ptr`; a dotted one a plain pointer, which says "I use it, someone else keeps it alive". There is hardly a `std::shared_ptr` in Slate: ownership is a tree, so nobody need count. (`Connection` and `Database` share a small common state, since a connection may outlive its database.)

**The order of destruction** follows from this: whoever *uses* must go before whoever *is used*. Members die in the reverse order of their declaration. [`Engine`](../../src/engine/engine.h#L50) declares disk, log, pool, catalog in this order, so they go catalog, pool, log, disk.

**Case study.** The pool's destructor writes dirty pages, and for that asks the log. If the log is gone already: a crash when closing, blamed on whichever test ran last. The comment at `set_log` describes it.

## 4.4 Views: pointing without owning

`std::string_view` and `std::span` are pointer plus length. They are quick, and they do *not* keep anything alive.

```cpp
std::string_view v = std::string("Ada");   // the string is gone at the semicolon
```

Slate uses views everywhere: tokens point into the SQL, `TupleRef` into a page, `Value` at a text. For each one must know: *who keeps this alive, and how long?*

| View | Points into | Valid until |
|---|---|---|
| `Token` | SQL text | the text goes |
| AST node | arena in `ParseResult` | that goes |
| `TupleRef` | a page | **the guard goes** |
| `Value` in a `Row` | texts of the row | the row goes |
| `Transaction*` | the transaction manager | commit or abort |

**Protection by the type system.** `Value::Varchar(std::string&&)` is deleted. So the mistake most often made does not compile:

```cpp
Value::Varchar("id-" + std::to_string(i));   // error: the text would be gone at once
```

### Case study: all rows get the last text

*From the project's notes; repeated here with a small program.* An `INSERT` of several rows put pieces of the last text into all rows. The texts were kept in a `std::vector<std::string>`, and the values pointed into it.

Two facts together make the fault:

1. When a vector grows, it moves its elements to another place.
2. A short `std::string` keeps its characters *in itself* (*small string optimisation*; up to 22 characters with libc++). So the characters move with it.

I put "Ada", "Grace", "Edgar" into a container one after another, and noted the address of the characters each time. Afterwards:

| Container | Addresses still right |
|---|---|
| `std::vector<std::string>` | 1 of 3 |
| `std::deque<std::string>` | 3 of 3 |

`std::deque` appends blocks and never moves existing elements. That is the repair in [`Row`](../../src/execution/executor.h#L50).

**Why it was hard to find:** with one row it works; with long texts it works, since those lie on the heap and stay there. Only *several rows with short texts* show it.

**When do addresses stay valid?**

| Container | On appending | On moving the container |
|---|---|---|
| `vector` | no | yes |
| `deque` | yes | yes, in practice |
| `list`, `map`, `unordered_map` | yes | yes |
| `string`, short | no | **no** |

### Case study: a transaction that was already gone

`Commit` destroys the transaction. A notes file tells of code that afterwards asked `txn->state()`. It seemed to work: the freed memory still contained the old value. The first repair moved the access a line, and it was again after the end. Today [`Connection::CommitLocked`](../../src/api/database.cpp#L135) sets its pointer to null *before* the call.

**The lesson.** If a call destroys something, forget your pointer first.

## 4.5 The arena

Hundreds of small nodes that are made together and vanish together: [chapter 9](09_sql_parser.md). The rule is: *individual freeing is impossible, and nobody's destructor runs.* Hence the check that types are trivially destructible.

**The standard library** has the same as `std::pmr::monotonic_buffer_resource`.

## 4.6 Alignment

A type of size 8 wants to lie at an address divisible by 8. The compiler sees to that in structs, by leaving gaps:

```cpp
struct A { char c; int64_t n; char d; };   // 24 bytes: 1 + 7 gap + 8 + 1 + 7 gap
struct B { int64_t n; char c; char d; };   // 16 bytes
```

Sort members by size, largest first, and less is lost. [`Value`](../../include/slate/value.h#L73) has 24 bytes and a `static_assert` that keeps it there, because there is one for every column of every row.

In `RID` the 4-byte page and the 2-byte slot make 8 bytes in memory, but 6 on the disk, since there each part is written singly.

**Larger alignments on purpose.** The pool's memory begins at a multiple of 4,096. [`Frame`](../../src/buffer/frame.h#L36) uses `alignas(128)`, for the reason in the next section.

## 4.7 The cache

Between processor and memory are caches. The unit is a *line*: 64 bytes on x86, 128 on Apple's processors.

| | Time |
|---|---|
| L1 | ~1 ns |
| L2 | ~5 ns |
| Memory | ~100 ns |

Whoever reads one byte gets 128. If the neighbours are needed next, they are free.

**Measured:** add up a matrix of 4,096 × 4,096 numbers, once row by row, once column by column.

| Order | Time |
|---|---|
| by rows (neighbours) | 1.0 ms |
| by columns (each step 16 KiB further) | 59 ms |

The same additions, a factor of 59. *That* is why a B+ tree node is an array and not a linked list, why slots stand side by side, and why an arena is good even apart from allocation.

**Where Slate loses here.** `std::map` in joins and groupings: each step to another node, somewhere. And a `std::vector` for two numbers per frame in LRU-K.

### False sharing

Two threads write to *different* variables that happen to lie in the *same* line. The line can only belong to one core at a time, so it travels back and forth.

**Measured:** each thread increments its own counter 20 million times.

| | 1 thread | 4 threads |
|---|---|---|
| Counters side by side | 1.9 ns | **38 ns** |
| Each with `alignas(128)` | 1.9 ns | 2.1 ns |

Eighteen times slower, and nothing in the program looks wrong. In Slate, everything that threads write separately stands apart: reader slots, marks, the pool's counters, `next_lsn_` and `flushed_lsn_`.

**The price** is memory: a frame takes 384 bytes instead of about 250.

## 4.8 Exception safety

Even without exceptions of one's own ([section 3.1](03_cpp_foundations.md)) the question is the same for `Status`: *what is the state if it goes wrong in the middle?*

| Guarantee | Means | Example |
|---|---|---|
| None | anything | |
| Basic | valid, but changed | `std::vector::insert` |
| Strong | as if never called | [`StructureChange::Install`](../../src/index/b_plus_tree.cpp#L160): works on copies |
| Never fails | | destructors, `swap` |

**The pattern for the strong one:** do everything that can fail on a *copy*; then exchange, with steps that cannot fail. A split works that way. And so does the whole transaction, with the log as the copy.

## 4.9 Common mistakes

1. *"`shared_ptr` is safer."* It hides the question of who owns it. Circles are never freed.
2. *"The destructor will see to it."* It cannot report errors.
3. *"A reference into a vector stays valid."* Until the next `push_back`.
4. *"It works, so the memory is still there."* Freed memory often still holds the old value. AddressSanitizer sees it.

## 4.10 Exercises

1. Write a `PageGuard` for a pool of your own. What happens with `g = std::move(g)`?
2. Repeat the experiment with vector and deque, and strings of 30 characters. What changes, and why?
3. Find the false sharing in `struct { std::atomic<int> a, b; }` with two threads. Measure.
4. Draw the lifetimes of all objects in the program of [section 1.7](01_introduction_and_project_overview.md).
