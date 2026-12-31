# 3. C++ foundations

The parts of C++ that Slate rests on, each explained from the beginning and with its place in the source. **After this:** [memory and lifetime](04_memory_and_object_lifetime.md), [concurrency](05_concurrency_and_synchronisation.md).

## 3.1 Errors as values

**The problem.** Nearly every operation of a database can fail: the disk is full, a row does not exist, a checksum is wrong. How does the caller get to know?

| | Forgetting possible? | Visible in the signature? | Cost if all is well | Cost of an error |
|---|---|---|---|---|
| Return code `int` | yes | hardly | almost nothing | the same |
| Exception | no, but one forgets *where* | no | nothing | microseconds |
| `Status` / `Result<T>` | the compiler warns | **yes** | one comparison | small |

Slate takes the third. [`Status`](../../include/slate/status.h#L63) is a success or an error with code and text; [`Result`](../../include/slate/status.h#L128) is a value *or* such an error.

```cpp
Result<Tuple> GetTuple(RID rid);          // can fail, and says so

SLATE_ASSIGN_OR_RETURN(Tuple row, heap.GetTuple(rid));   // take the value, or pass the error up
```

**How it is built.** `Status` contains a single pointer, null for "all right". So success costs 8 bytes and no allocation; only an error allocates. The same reason why one uses it at all: errors are rare, and success must be cheap.

```cpp
std::unique_ptr<State> state_;  // nullptr == OK
```

**`[[nodiscard]]`** on the class makes the compiler warn whenever a returned `Status` is ignored. Slate compiles with warnings as errors in CI. If ignoring is meant, one writes `(void)`, and the reader sees the intention.

**`std::expected`** in C++23 is the same thing in the standard library. Slate is C++20.

**What about `value()` on an error?** [`Result::value`](../../include/slate/status.h#L157) ends the program, in release builds too. `std::optional` would silently return garbage there. The comment tells that a test once did exactly that, and passed.

### Exceptions exist nevertheless

`std::vector::push_back` throws `std::bad_alloc` when memory runs out, whether one uses `Status` or not. The design says the API catches everything. It does not (**R-38**). *A project that decides against exceptions must still say what happens when one comes.*

### Two kinds of failure

| | Example | Reaction |
|---|---|---|
| The *world* is not as hoped | file missing, checksum wrong | `Status` |
| The *program* is wrong | an impossible state | `SLATE_CHECK`: `abort()` |

Why abort instead of returning an error? After an impossible state, one no longer knows what memory contains. To go on means perhaps writing garbage to the disk. Recovery will clean up.

`SLATE_ASSERT` does the same in debug builds only, for checks that would be too expensive.

**The borderline is a matter of judgement.** `FeasibleSplit` uses `SLATE_CHECK(n >= 2)`, because "a full leaf always has two entries". That was wrong (R-1), and the user's process pays.

## 3.2 Bytes and objects

**The problem.** From the disk come 8,192 bytes. At place 28 is a 4-byte number. How does one read it?

```cpp
auto* p = reinterpret_cast<const uint32_t*>(page + 28);
uint32_t next = *p;                                       // looks right; is not allowed
```

Three separate faults:

1. **Alignment.** A `uint32_t` must lie at an address divisible by 4. If the page begins at an odd address, this is undefined.
2. **Strict aliasing.** The compiler may assume that a `uint32_t*` never points to something that is not a `uint32_t`. It may therefore reorder reads and writes. The bytes in the buffer never were a `uint32_t` object.
3. **Padding**, if one does the same with a whole `struct`: the compiler may leave gaps between members, and the file format then depends on the compiler.

**Undefined behaviour** does not mean "crashes". It means: the standard promises nothing. Usually it works, until a newer compiler optimises more cleverly.

**Right:**

```cpp
uint32_t LoadU32(const std::byte* p) {
  uint32_t v;
  std::memcpy(&v, p, sizeof v);
  return v;
}
```

**And the cost?** None. Apple clang 21 with `-O2`, real output:

```text
arm64:   ldr  w0, [x0]          x86-64:  movl  (%rdi), %eax
         ret                             retq
```

One instruction. The compiler knows `memcpy`. [`LoadU32`](../../src/storage/page/page_layout.h#L32) is used for every number in a page.

**Byte order.** For keys the highest byte must come first ([chapter 8](08_indexing_and_bplus_trees.md)): one more instruction, `rev` or `bswapl`.

**Why `std::byte` and not `char`?** `char` is a character, a number and raw memory at once. `std::byte` is only memory: `b + 1` does not compile.

**`std::span<const std::byte>`** is pointer plus length. A function that takes one knows where the end is. In Slate nearly all functions on pages take spans.

## 3.3 Move and copy

**Copying** makes a second, independent object. **Moving** hands the contents over and leaves an empty shell. For a `std::vector` with a million entries: a million copies, or three pointers.

```cpp
Result<Tuple> r = heap.GetTuple(rid);
Tuple row = std::move(r).value();    // takes the bytes over; no copy
```

`std::move` moves *nothing*. It is a cast that says "you may take this apart". The moving is done by the constructor that is chosen because of it.

**Four kinds of type in Slate:**

| Kind | Copy | Move | Example | Reason |
|---|---|---|---|---|
| Value | yes | yes | `RID`, `Value` | small, no owner |
| Owner | no | yes | `PageGuard`, `FileHandle`, `Row` | a second owner would release twice |
| Place | no | **no** | `Frame`, `LogManager`, `Transaction` | others hold its address |
| Interface | no | no | `Executor` | used through pointers |

The third row is one that people forget. A `Frame` contains a mutex on which threads wait. If it moved, they would wait at an empty place.

**`noexcept` on a move constructor** is not decoration. When `std::vector` grows, it moves its elements only if that cannot throw; otherwise it copies them.

**The moved-from object must still be valid.** [`PageGuard`](../../src/buffer/page_guard.h#L26) sets the source's pointer to null, so its destructor does nothing. [`Arena`](../../src/common/arena.h#L23)'s generated move forgets that: the old one still points to memory it no longer owns. Harmless as long as nobody uses it (**R-9**).

### Return without copying

```cpp
Schema MakeSchema() { Schema s; …; return s; }   // no copy, usually no move
```

The compiler builds `s` directly where the caller wants it (*NRVO*). For `return Schema{…}` that is even guaranteed since C++17. `return std::move(s)` would *prevent* it.

## 3.4 Templates and compile time

**A template** is a pattern for code. The compiler makes one version for each type used. Slate uses it sparingly, a dozen places. Three good reasons occur:

- **Containers,** such as `Result<T>`.
- **A function as an argument that is to be inlined.** [`BufferPoolManager::TryReadUnpinned`](../../src/buffer/buffer_pool_manager.h#L133) takes `Read&& read`. With `std::function` there would be an indirect call, 1 to 2 ns, in a function that itself takes only some nanoseconds.
- **Checks when compiling.**

```cpp
template <typename T, typename... Args>
T* Make(Args&&... args) {
  static_assert(std::is_trivially_destructible_v<T>, "...");
  …
}
```

If somebody puts a type with a `std::string` into the arena, it does not compile, and the message says why. *The best time to find a mistake is before there is a program.*

**Concepts** (C++20) say in the signature what a type must be able to do. Slate has none; `Read` could be `std::invocable<std::span<const std::byte>>`.

**`constexpr`** functions can run while compiling. The table of keywords is checked that way:

```cpp
static_assert(KeywordsAreSorted());
```

**`constinit`** guarantees that a global object is ready before any code runs. The [`ReadMarks`](../../src/buffer/read_marks.h#L15) need that, since a thread could use them early.

**Virtual or template?** Both choose code by type.

| | `virtual` | Template |
|---|---|---|
| Decided | when running | when compiling |
| Cost | an indirect call | none; more machine code |
| Types may be unknown | yes | no |
| In Slate | operators, replacement policy | the callback above |

A plan is built from SQL at run time, so operators *must* be virtual.

## 3.5 Undefined behaviour: what a database meets

| Kind | Example | In Slate |
|---|---|---|
| Signed overflow | `INT_MAX + 1` | SQL's `+` uses `__builtin_add_overflow` and reports an error |
| Reading beyond the end | bad offset in a row | R-3: 16-bit offsets overflow, and writing goes beyond the buffer |
| Use after the end of life | a view of a string that has moved | [chapter 4](04_memory_and_object_lifetime.md) |
| Data race | two threads, one writes, no order | [chapter 5](05_concurrency_and_synchronisation.md) |
| Stack overflow | unlimited recursion | R-4 |

**Unsigned overflow is defined:** it wraps round. That is not comforting. R-3 is just such a defined wrap: `uint16_t` 65,536 becomes 0, quite legally, and *after that* the heap is destroyed.

**Tools.** AddressSanitizer finds reading and writing outside, UBSan overflow and alignment, ThreadSanitizer races. All three run in Slate's CI. They find only what is *executed*: R-3 had never been executed.

## 3.6 Interfaces and dependency inversion

The buffer pool must be able to say "flush the log". The log manager is in a module *above*. Were the pool to include it, there would be a circle.

```cpp
class LogFlushInterface {                       // belongs to the pool
 public:
  virtual ~LogFlushInterface() = default;
  virtual Status EnsureFlushed(lsn_t lsn) = 0;
};
class LogManager : public LogFlushInterface …   // implements it, above
```

The pool says what it *needs*, someone else supplies it. In tests, that is a small class that notes the order of calls.

**The virtual destructor** is needed when somebody deletes through a pointer to the base. Without it: undefined.

## 3.7 Patterns you will meet

| Pattern | Where |
|---|---|
| RAII | guards, files, locks |
| Factory with `Result` | `DiskManager::Open`, `LogManager::Open`: a constructor cannot return an error |
| Strategy | `Replacer`: LRU, CLOCK, LRU-K |
| Iterator | `TableIterator`, `Executor` |
| Facade | `Database` in front of a dozen modules |
| View | `ConstSlottedPage`, `LeafView`, `TupleRef`: meaning over someone else's bytes |

**The trap of the factory.** When `Open` fails halfway, the half-built object is destroyed: *its destructor runs*. In a throwing constructor it would not. [`DiskManager::~DiskManager`](../../src/storage/disk/disk_manager.cpp#L26) did not expect that and writes a header: R-31, the worst defect in the project.

## 3.8 Common mistakes

1. *"`reinterpret_cast` is faster than `memcpy`."* The same instruction.
2. *"`std::move` in `return` helps."* It hinders.
3. *"`const` means it never changes."* `const T&` means that *I* do not change it.
4. *"Undefined behaviour shows up in tests."* Seldom.

## 3.9 Exercises

1. Write `Result<T>` with `std::variant<T, Status>`. What becomes simpler, what does not? *(One object instead of two; but `Result<Status>` is ambiguous.)*
2. Why is `Result(T value)` not `explicit`? *(So that `return row;` works.)*
3. Compile `LoadU32` with `-O0` and with `-O2` and compare.
4. Give `Arena` a correct move constructor. *(`std::exchange` for each member.)*

## 3.10 Questions

1. *What is the rule of five, and of zero?* If a class needs one of destructor, two copies, two moves, it usually needs all five. Better: own things through members that do it right, and write none.
2. *Why is `Value` a hand-written union and not `std::variant`?* A size of 24 bytes, trivially copyable, and the type also exists for NULL. *(Inferred; the source gives size and copyability as conditions.)*
3. *When would you use exceptions in a database?* For errors that nearly every function could have and hardly one handles, such as a lack of memory.
