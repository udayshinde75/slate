# `src/buffer/replacer/clock_replacer.cpp`

**Why it exists.** The hand of [`clock_replacer.h`](clock_replacer.h.md).

### `ClockReplacer::Evict`

<!--facts-->**Where** [clock_replacer.cpp:26–47](../../../../../../src/buffer/replacer/clock_replacer.cpp#L26) · **Called by** no call found in the engine, tools or benchmarks · **Runs in the tests** 5,708<!--/facts-->

At most two rounds: in the first, every bit may be set and is cleared; in the second, a candidate must turn up. So it ends always, in O(frames) at worst and O(1) on average.

**Worked example.** Frames 0–3, all evictable, bits 1 0 1 1, hand at 0. Step 1: frame 0 has its bit set → clear it, move on. Step 2: frame 1 is clear → victim. The hand is at 2.

| Function | Defined | What it does |
|---|---|---|
| `ClockReplacer::ClockReplacer` | [clock_replacer.cpp:7](../../../../../../src/buffer/replacer/clock_replacer.cpp#L7) | One slot per frame. |
| `ClockReplacer::RecordAccess` | [clock_replacer.cpp:9–16](../../../../../../src/buffer/replacer/clock_replacer.cpp#L9) | Sets the bit, unless it is a scan. |
| `ClockReplacer::SetEvictable` | [clock_replacer.cpp:18–24](../../../../../../src/buffer/replacer/clock_replacer.cpp#L18) | Sets the flag and counts. Adding `size_t(-1)` subtracts one: defined for unsigned numbers, but hard to read. |
| `ClockReplacer::Remove` | [clock_replacer.cpp:49–54](../../../../../../src/buffer/replacer/clock_replacer.cpp#L49) | Resets the slot. |
