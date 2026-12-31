# `tests/unit/common/crc32c_test.cpp`

**What it checks.** The checksum. [Source](../../../../../../tests/unit/common/crc32c_test.cpp)

**How.** Known values from RFC 3720, hardware against tables, every single flipped bit of a page.

6 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [19](../../../../../../tests/unit/common/crc32c_test.cpp#L19) | `Crc32c` | `KnownVectors` | RFC 3720 (iSCSI) appendix B CRC-32C test vectors, plus the standard "123456789" check value. These pin the polynomial, the bit reflection and the pre/post inversion -- all four of which are easy to get subtly wrong. |
| [41](../../../../../../tests/unit/common/crc32c_test.cpp#L41) | `Crc32c` | `EmptyInputIsZero` |  |
| [49](../../../../../../tests/unit/common/crc32c_test.cpp#L49) | `Crc32c` | `HardwarePathAgreesWithScalarReference` | The property that actually matters day to day: whichever hardware path the dispatcher picked must agree with the scalar reference on every input. This is what makes the SIMD/hardware paths safe to trust. |
| [76](../../../../../../tests/unit/common/crc32c_test.cpp#L76) | `Crc32c` | `IncrementalEqualsOneShot` | Chunked computation must equal the one-shot computation, or streaming a page through a scatter/gather write would produce a different checksum than verifying it on read. |
| [93](../../../../../../tests/unit/common/crc32c_test.cpp#L93) | `Crc32c` | `DetectsEverySingleBitFlipInAPage` | The reason the checksum exists: a single flipped bit anywhere must change it. |
| [110](../../../../../../tests/unit/common/crc32c_test.cpp#L110) | `Crc32c` | `ReportsWhichImplementationIsActive` |  |
