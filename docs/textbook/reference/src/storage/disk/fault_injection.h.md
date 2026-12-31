# `src/storage/disk/fault_injection.h`

**Why it exists.** To let the process die at an exactly chosen write. **Used by** `FileHandle::WriteAt` and `tests/recovery/crash_matrix_test.cpp`.

Killing a process at random times almost never hits a gap of a few microseconds. The comment tells how that was noticed: a deliberately broken alternation of the header slots was not detected by the crash test. Counting writes turns chance into a list. "Die before write number *n*", for each *n*, visits every gap.

It is a *seam*, not a mock: the real file, the real system calls; only the moment of death is chosen.

### `fault::FaultKind`

<!--facts-->**Where** [fault_injection.h:24–29](../../../../../../src/storage/disk/fault_injection.h#L24)<!--/facts-->

| Value | Effect |
|---|---|
| `kNone` | Nothing |
| `kAbortBeforeWrite` | Die, the write never happens |
| `kAbortAfterWrite` | Meant: write, then die. In fact: nothing happens, see [`OnWrite`](fault_injection.cpp.md) |
| `kTearWrite` | Write the first half, sync, die |

### `fault::Injector`

<!--facts-->**Where** [fault_injection.h:31–35](../../../../../../src/storage/disk/fault_injection.h#L31)<!--/facts-->

The counter, the number to stop at (from 1; 0 = off), and the kind. The counter is atomic since several threads write.

## Tests

It is itself a test tool.
