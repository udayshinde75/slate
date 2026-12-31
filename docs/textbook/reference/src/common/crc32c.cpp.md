# `src/common/crc32c.cpp`

Three implementations of CRC-32C and the choice between them.

## The idea

Treat the message as a polynomial whose coefficients are its bits, each 0 or 1. Divide it by a fixed generator polynomial, with coefficients modulo 2, so that addition and subtraction are both XOR. The remainder, 32 bits, is the checksum. Any single error burst of up to 32 bits changes the remainder, because a polynomial of smaller degree cannot be a multiple of the generator. Longer damage slips through with probability of about 2⁻³².

*Castagnoli's* polynomial `0x1EDC6F41` detects more patterns at typical lengths than the older one used by Ethernet and zip, and both x86 (SSE4.2) and ARMv8 have an instruction for it.

Bits are processed lowest first, so the code uses the *reflected* polynomial `0x82F63B78`. The register is inverted before and after. Without the first inversion, leading zero bytes would not affect the result.

### `MakeTables`

<!--facts-->**Where** [crc32c.cpp:27–44](../../../../../src/common/crc32c.cpp#L27) · **Called by** no call found in the engine, tools or benchmarks · **Runs in the tests** 0<!--/facts-->

Builds eight tables of 256 entries at compile time (`constexpr`), 8 KiB in all. `t[0][b]` is the effect of one byte `b`. `t[j][b]` is the effect of `b` followed by `j` zero bytes, computed from `t[j−1]`.

### `Crc32cScalar`

<!--facts-->**Where** [crc32c.cpp:97–115](../../../../../src/common/crc32c.cpp#L97) · **Called by** `Crc32c` · **Runs in the tests** 312<!--/facts-->

**Slice-by-8.** The simple method needs one table lookup per byte, each depending on the last. Since the checksum is linear over XOR, the effects of eight bytes can be looked up independently and combined:

1. Load 8 bytes with `memcpy`, so alignment does not matter, and XOR the running value into the first four.
2. Look up each byte in the table for its distance from the end of the group: byte 0 in `t[7]`, byte 7 in `t[0]`.
3. XOR the eight results.
4. Finish the last 0 to 7 bytes one at a time.

O(n), and several times faster than byte by byte, because the eight loads can run at once. It relies on little-endian byte order.

### `Crc32cArm`

<!--facts-->**Where** [crc32c.cpp:68–80](../../../../../src/common/crc32c.cpp#L68) · **Called by** `Crc32c` · **Runs in the tests** 3,242,522<!--/facts-->

The same loop with the ARMv8 instructions `crc32cd` (8 bytes) and `crc32cb` (1 byte). Compiled only where the compiler says that the CPU has them, which is always so on Apple Silicon. The caller does the inversions. The x86 twin, `Crc32cSse42`, is compiled on x86-64 with a `target` attribute, so the rest of the file does not need SSE4.2.

**Improvement.** The instruction takes about three cycles but one can start every cycle. Running three interleaved streams and combining them would be about three times as fast. A page of 8 KiB is 1,024 steps, on the order of a microsecond: small beside a disk read, but not beside a page already in the operating system's cache.

### `DetectImpl`

<!--facts-->**Where** [crc32c.cpp:83–91](../../../../../src/common/crc32c.cpp#L83) · **Called by** no call found in the engine, tools or benchmarks · **Runs in the tests** 27<!--/facts-->

Picks the implementation: ARM if compiled in, otherwise SSE4.2 if the CPU reports it, otherwise scalar.

`kActiveImpl` is a global initialised by this function. On x86 that happens at program start, in an order the language does not fix between source files. If another file's static initialiser computed a checksum first, it would read zero, which is `kScalar`: slower but right. That is a pleasant property of the enum's order. It is not stated anywhere, so reordering the enum could break it.

### `Crc32c`

<!--facts-->**Where** [crc32c.cpp:117–131](../../../../../src/common/crc32c.cpp#L117) · **Called by** `ComputePageChecksum`, `LogManager::ValidateWalHeader`, `LogManager::WriteWalHeader`, `LogRecord::Decode`, `LogRecord::EncodeInto` · **Calls** `Crc32cArm`, `Crc32cScalar` · **Runs in the tests** 3,242,479<!--/facts-->

Switches on `kActiveImpl` and inverts before and after for the hardware versions. The scalar version inverts for itself. The branch always goes the same way, so prediction makes it almost free.

### `Crc32cActiveImpl`

<!--facts-->**Where** [crc32c.cpp:133](../../../../../src/common/crc32c.cpp#L133) · **Called by** no call found in the engine, tools or benchmarks · **Runs in the tests** 1<!--/facts-->

Which implementation is in use, for tests.

### `Crc32cImplName`

<!--facts-->**Where** [crc32c.cpp:135–142](../../../../../src/common/crc32c.cpp#L135) · **Called by** no call found in the engine, tools or benchmarks · **Runs in the tests** 1<!--/facts-->

Its name, for people.

## Tests

`crc32c_test.cpp`: the vectors published in RFC 3720, `"123456789"`, incremental use, random data against the scalar version, and that the hardware version was in fact chosen. The coverage shown for this file, about two thirds of its lines, reflects running only one platform's path.
