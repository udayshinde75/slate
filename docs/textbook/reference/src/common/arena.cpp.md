# `src/common/arena.cpp`

The parts of [`Arena`](arena.h.md) that need not be inlined.

### `Arena::Arena`

<!--facts-->**Where** [arena.cpp:11–12](../../../../../src/common/arena.cpp#L11) · **Called by** no call found in the engine, tools or benchmarks · **Runs in the tests** 72,888<!--/facts-->

Remembers the size of the first block, at least 64 bytes. It allocates nothing yet, so an arena that is never used costs nothing.

### `Arena::AddBlock`

<!--facts-->**Where** [arena.cpp:14–23](../../../../../src/common/arena.cpp#L14) · **Called by** `Arena::Allocate` · **Runs in the tests** 32,638<!--/facts-->

Gets a block of `max(min_bytes, next_block_size_)` and points the cursor at it. The rest of the previous block is given up. Then the next size doubles, capped at 1 MiB.

Doubling means that *n* bytes need O(log *n*) blocks. The memory comes from `std::make_unique<std::byte[]>`, which also zeroes it, so each new block costs O(size). `make_unique_for_overwrite` (C++20) would skip that, since the arena promises nothing about contents.

### `Arena::Allocate`

<!--facts-->**Where** [arena.cpp:25–54](../../../../../src/common/arena.cpp#L25) · **Called by** `Arena::CopyString`, `Arena::Make`, `Arena::MakeArray` · **Calls** `Arena::AddBlock` · **Runs in the tests** 518,515<!--/facts-->

Returns `bytes` bytes aligned to `alignment`.

**Flow**

1. Assert, in debug builds, that the alignment is a power of two. Treat 0 bytes as 1, so every call returns a distinct address.
2. Round the cursor up: `(addr + a − 1) & ~(a − 1)`. This works because, for a power of two, clearing the low bits rounds down, and adding `a − 1` first turns that into rounding up.
3. If there is no block, or padding and request do not fit, call `AddBlock(bytes + alignment)`. The extra `alignment` bytes guarantee that the request still fits after aligning inside the new block.
4. Advance the cursor and return the old, aligned position.

**Worked example.** Cursor at address 1005, 91 bytes left, request 24 bytes aligned to 8. `(1005 + 7) & ~7 = 1008`, so padding is 3. `3 + 24 ≤ 91`, so 1008 is returned; the cursor becomes 1032 and 64 bytes remain.

**Cost.** O(1), amortised over blocks; no system call in the common case. **Failure:** `std::bad_alloc` from a new block. **Space:** at worst, a request larger than what is left wastes the rest of the block.

**Improvement.** Steps 2 and 4 are written twice, once for each path. A loop, or allocating the block first and falling through, would remove the copy.

### `Arena::CopyString`

<!--facts-->**Where** [arena.cpp:56–61](../../../../../src/common/arena.cpp#L56) · **Called by** `Binder::ResolveOutputReference`, `Lexer::LexString` · **Calls** `Arena::Allocate` · **Runs in the tests** 53<!--/facts-->

Copies characters into the arena and returns a view of them. An empty input returns an empty view and allocates nothing. The lexer uses it for string literals that contain escaped quotes, whose text is not in the source as such.

### `Arena::Reset`

<!--facts-->**Where** [arena.cpp:63–74](../../../../../src/common/arena.cpp#L63) · **Called by** no call found in the engine, tools or benchmarks · **Runs in the tests** 2<!--/facts-->

Drops all blocks but the first and starts again, so that a loop of parse and reset does not allocate each time. `next_block_size_` stays at its grown value, so the second block after a reset may be large.

**Not used by the engine:** every parse creates a new arena. Only the tests call it.
