# `src/common/stack_guard.h`

**Why it exists.** SQL can be nested as deeply as its author likes, and parsing, binding, evaluating and printing it all recurse. Without a limit, ten thousand opening brackets end the process: a stack overflow is not an error a program can catch. A fixed depth limit is hard to choose, because stacks differ. The comment gives the numbers: macOS gives the first thread 8 MiB and every other one 512 KiB. So the recursive functions ask how much is left. The implementation is in [`stack_guard.cpp`](stack_guard.cpp.md).

**Used by** `Parser::ParseExpr`, the binder, the evaluator and the printers.

### `StackRemaining`

<!--facts-->**Where** [stack_guard.h:13](../../../../../src/common/stack_guard.h#L13) · **Called by** `Parser::ParseExpr` · **Calls** `Current`, `Remaining` · **Runs in the tests** not measured<!--/facts-->

Bytes left on the calling thread's stack.

`StackIsLow` is true once three quarters are used. The last quarter is reserve: room to build an error and unwind.
