# `src/common/crc32c.h`

**Why it exists.** Every page and every log record carries a checksum, so that damaged bytes are noticed when read and not believed. This header offers one: CRC-32C. **Used by** `page_layout.cpp`, `log_record.cpp`, `log_manager.cpp` and tests. The implementation is in [`crc32c.cpp`](crc32c.cpp.md), with the theory.

### `Crc32cImpl`

<!--facts-->**Where** [crc32c.h:22](../../../../../src/common/crc32c.h#L22)<!--/facts-->

Which implementation was chosen at run time: `kScalar`, `kSse42` or `kArmCrc`. `kScalar` is 0, which matters; see `DetectImpl`.

### `Crc32c`

<!--facts-->**Where** [crc32c.h:31–33](../../../../../src/common/crc32c.h#L31), [crc32c.h:34–36](../../../../../src/common/crc32c.h#L34) · **Called by** `ComputePageChecksum`, `LogManager::ValidateWalHeader`, `LogManager::WriteWalHeader`, `LogRecord::Decode`, `LogRecord::EncodeInto` · **Calls** `Crc32cArm`, `Crc32cScalar` · **Runs in the tests** 0, 2<!--/facts-->

The checksum of a byte range. Three overloads: one with a running value, for data in several pieces, and two conveniences for a span and a string view.

- **Input:** the previous result, or 0 to start; a pointer; a length. **Output:** 32 bits.
- **Law:** `Crc32c(Crc32c(0, a), b)` equals the checksum of `a` followed by `b`. `crc32c_test` checks it.
- **Cost:** O(n), no allocation, `noexcept`, safe from any thread.

`Crc32cScalar`, declared here too, always uses the portable version, so that the hardware versions can be compared with it.
