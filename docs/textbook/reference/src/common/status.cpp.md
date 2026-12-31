# `src/common/status.cpp`

The parts of [`Status`](../../include/slate/status.h.md) that are too large to inline, and the two functions that end the process. They are out of line so that the header stays light and the failing paths take no space in the callers.

### `StatusCodeToString`

<!--facts-->**Where** [status.cpp:11–37](../../../../../src/common/status.cpp#L11) · **Called by** no call found in the engine, tools or benchmarks · **Runs in the tests** 295<!--/facts-->

A `switch` over every code, without `default`, so the compiler warns when a new code is not handled. The final `return "Unknown"` covers a value that is not an enumerator, which can come from a cast. Returns string literals, so it allocates nothing and the result lives forever.

### `Status::Status`

<!--facts-->**Where** [status.cpp:39–41](../../../../../src/common/status.cpp#L39), [status.cpp:43–44](../../../../../src/common/status.cpp#L43) · **Called by** no call found in the engine, tools or benchmarks · **Runs in the tests** 191,928, 2,237,209<!--/facts-->

- **From a code and message:** allocates a `State` holding a copy of the message, unless the code is `kOk`. The header declares it without `explicit`, which is what lets the named constructors write `return {code, message};`.
- **Copy:** allocates a second `State`. O(length of the message).
- **Exceptions:** both can throw `std::bad_alloc`. Reporting an out-of-memory condition therefore needs memory.

### `Status::operator=`

<!--facts-->**Where** [status.cpp:46–51](../../../../../src/common/status.cpp#L46) · **Called by** `Binder::BindWindowFunction`, `BufferPoolShard::FlushFrameLocked`, `CmdVerify`, `Connection::ExecuteLocked`, `Engine::Fail`, `IndexIterator::CheckIsLeaf`, `IndexIterator::Materialize`, `IndexIterator::MaterializeBackward`, `IndexIterator::operator--` and 7 more · **Runs in the tests** 16,685<!--/facts-->

Copy assignment. The new state is built before the old one is released, because `reset(new …)` evaluates its argument first, so a failed allocation leaves the target unchanged: the strong exception guarantee.

### `Status::ToString`

<!--facts-->**Where** [status.cpp:53–61](../../../../../src/common/status.cpp#L53) · **Called by** `CmdFreeList`, `CmdPage`, `CmdPages`, `CmdSummary`, `CmdVerify`, `Connection::ExecuteLocked`, `DiskManager::LoadExisting`, `FailUnwrap`, `Main` and 1 more · **Calls** `StatusCodeToString` · **Runs in the tests** 274<!--/facts-->

`"OK"`, or the code's name followed by the message. Used by the shell, by tests, and in log output. The comment in the header shows the form `kCorruption: …`; the real output is `Corruption: …`.

### `Status::WithContext`

<!--facts-->**Where** [status.cpp:63–69](../../../../../src/common/status.cpp#L63) · **Called by** no call found in the engine, tools or benchmarks · **Runs in the tests** 2<!--/facts-->

Returns a new status with the same code and `context: ` in front of the message, so that an error can say what was being attempted at each level. An OK status stays OK. No code in `src/` uses it at present, only `status_test`.

### `FailUnwrap`

<!--facts-->**Where** [status.cpp:71–78](../../../../../src/common/status.cpp#L71) · **Called by** no call found in the engine, tools or benchmarks · **Runs in the tests** 0<!--/facts-->

Prints the status of a failed `Result` whose value was read, and aborts. It uses `fprintf` and `fflush`, not streams, so that it works during static initialisation and destruction. `[[noreturn]]` lets the compiler drop the code after the call.

### `detail::FailCheck`

<!--facts-->**Where** [status.cpp:82–92](../../../../../src/common/status.cpp#L82) · **Called by** `AlignedSlab::Allocate`, `AppendRid`, `Arena::Allocate`, `BPlusTree::Create`, `BPlusTree::InsertIntoParent`, `BPlusTree::SplitLeafAndInsert`, `Binder::Bind`, `Binder::BindForcingIndexes`, `BufferPoolManager::Create` and 59 more · **Runs in the tests** 0<!--/facts-->

The end of every failed assertion: condition, message, file, line and function to standard error, then `std::abort`. Aborting and not exiting is deliberate. No destructor runs, so no half-changed page is written out and no clean shutdown is recorded; the next open recovers from the log. It also leaves a core dump.

**Runs in the tests** is 0 for the last two because a process that aborts writes no coverage data. `status_test` checks them with a death test, which runs in a child process.
