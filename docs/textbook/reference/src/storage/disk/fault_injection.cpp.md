# `src/storage/disk/fault_injection.cpp`

**Why it exists.** Implements [`fault_injection.h`](fault_injection.h.md). The pointer to the injector is a plain global, so that it survives `fork`: the test installs it, and the child process dies.

### `fault::OnWrite`

<!--facts-->**Where** [fault_injection.cpp:15–36](../../../../../../src/storage/disk/fault_injection.cpp#L15) · **Called by** `FileHandle::WriteAt` · **Runs in the tests** 53,918<!--/facts-->

Without `SLATE_FAULT_INJECTION`, returns its argument; as it lives in another file, a call remains unless the linker inlines it. With it: counts, and at the chosen number ends the process with `_exit(97)`, or returns half the length for `WriteAt` to finish the job with `_exit(98)`. `_exit` runs no destructors; anything softer would be a shutdown, not a crash.

**`kAbortAfterWrite` does nothing.** It returns the full length like `kNone`, and `WriteAt` dies only if the length was shortened. A test choosing this kind would run through without a crash, and pass. No test does so now; "after write *n*" is the same as "before write *n* + 1", so nothing is missing. The value should be removed or made to work.

| Function | Defined | What it does |
|---|---|---|
| `fault::Current` | [fault_injection.cpp:12](../../../../../../src/storage/disk/fault_injection.cpp#L12) | The installed injector. |
| `fault::Install` | [fault_injection.cpp:13](../../../../../../src/storage/disk/fault_injection.cpp#L13) | Installs one; null removes it. |

## Tests

`tests/recovery/crash_matrix_test.cpp`.
