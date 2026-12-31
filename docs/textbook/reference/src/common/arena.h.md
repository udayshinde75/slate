# `src/common/arena.h`

**Why it exists.** A syntax tree is built from many small nodes that all die together. An arena suits that exactly: allocation moves a pointer, and freeing everything takes a few calls. **Used by** the parser (`ParseResult` owns the arena of the syntax tree) and the binder (`BoundStatement` owns another, for the bound expressions). Plan operators do *not* live in an arena: they own vectors and strings, so `std::unique_ptr` holds them. **Depends on** `config.h` and the standard library. The slower parts are in [`arena.cpp`](arena.cpp.md).

## Types

### `Arena`

<!--facts-->**Where** [arena.h:23–86](../../../../../src/common/arena.h#L23)<!--/facts-->

**Purpose.** Hand out memory that is freed all at once.

**Data members**

| Member | Purpose |
|---|---|
| `blocks_` | The memory: a vector of owned blocks |
| `cursor_` | The next free byte of the last block |
| `remaining_` | Bytes left in the last block |
| `next_block_size_` | Doubles with each block, up to 1 MiB |
| `bytes_used_` | Bytes handed out, padding not counted. Diagnostics |
| `bytes_allocated_` | Bytes obtained from the system. Diagnostics |

**Invariant.** `[cursor_, cursor_ + remaining_)` lies inside the last block, or `cursor_` is null and there are no blocks.

**Ownership.** The arena owns the bytes. The objects in them are never destroyed, only forgotten, so `Make` and `MakeArray` refuse, at compile time, any type whose destructor does something. A node with a `std::vector` member would leak; the tree uses `std::span` into the arena instead.

**Copying** is deleted. **Moving is defaulted, and that is a trap.** The vector of blocks moves, but `cursor_` and `remaining_` are plain values, so the moved-from arena keeps pointing into memory that now belongs to the other one. Allocating from a moved-from arena would overwrite the new owner's nodes. Slate never does so: `ParseResult` is moved out of the parser and the old one discarded. A move constructor using `std::exchange` would remove the trap. This is finding R-9 in [chapter 20](../../../20_weaknesses_and_future_improvements.md).

**Threads.** None; each parse has its own arena.

**Alternatives.** `std::pmr::monotonic_buffer_resource` does the same job in the standard library. The hand-written version adds the compile-time destructor check and the byte counts.

### `Arena::Block`

<!--facts-->**Where** [arena.h:75–78](../../../../../src/common/arena.h#L75)<!--/facts-->

One allocation: owned bytes and their size.

## Functions

| Function | Defined | What it does |
|---|---|---|
| `Arena::Arena` | [arena.h:31](../../../../../src/common/arena.h#L31), [arena.h:33](../../../../../src/common/arena.h#L33) | The move constructor, defaulted. The other constructor is in `arena.cpp`. |
| `Arena::operator=` | [arena.h:32](../../../../../src/common/arena.h#L32), [arena.h:34](../../../../../src/common/arena.h#L34) | Move assignment, defaulted. The same caution applies. |
| `Arena::~Arena` | [arena.h:29](../../../../../src/common/arena.h#L29) | Frees the blocks. No object's destructor runs. |
| `Arena::BytesUsed` | [arena.h:68](../../../../../src/common/arena.h#L68) | Bytes handed out since the last `Reset`. |
| `Arena::BytesAllocated` | [arena.h:69](../../../../../src/common/arena.h#L69) | Bytes held from the system. |
| `Arena::BlockCount` | [arena.h:70](../../../../../src/common/arena.h#L70) | How many blocks there are. |

### `Arena::Make`

<!--facts-->**Where** [arena.h:43–49](../../../../../src/common/arena.h#L43) · **Called by** `Binder::Make`, `Binder::ResolveOutputReference`, `Parser::MakeNode`, `Parser::ParseWindow` · **Calls** `Arena::Allocate` · **Runs in the tests** 145,682<!--/facts-->

Constructs a `T` in the arena and returns a pointer that stays valid until `Reset` or destruction.

1. `static_assert` that `T` is trivially destructible.
2. `Allocate(sizeof(T), alignof(T))`.
3. Placement `new`, with the arguments perfectly forwarded.

If the constructor throws, the bytes are lost until the arena goes, which is harmless.

### `Arena::MakeArray`

<!--facts-->**Where** [arena.h:52–58](../../../../../src/common/arena.h#L52) · **Called by** `Binder::BindExpr`, `Binder::BindScalarFunction`, `Binder::BindSubquery`, `Parser::Intern` · **Calls** `Arena::Allocate` · **Runs in the tests** 67,585<!--/facts-->

`count` value-initialised objects in a row, returned as a span; an empty span for zero. `sizeof(T) * count` is not checked for overflow. Counts come from vectors already in memory, so that cannot happen here.

## Tests

`tests/unit/common/arena_test.cpp`: alignment, growth, large requests, reset, strings, arrays.
