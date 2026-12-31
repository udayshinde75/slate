# `src/common/stack_guard.cpp`

### `Bounds`

<!--facts-->**Where** [stack_guard.cpp:10–13](../../../../../src/common/stack_guard.cpp#L10)<!--/facts-->

Where the thread's stack ends and how large it is. The stack grows down, so `bottom` is the lowest address.

### `Find`

<!--facts-->**Where** [stack_guard.cpp:15–32](../../../../../src/common/stack_guard.cpp#L15) · **Called by** `Current` · **Runs in the tests** 59<!--/facts-->

Asks the operating system. macOS has `pthread_get_stackaddr_np`, which returns the *top*, and `pthread_get_stacksize_np`; Linux has `pthread_getattr_np` and `pthread_attr_getstack`, which returns the bottom. Neither is standard POSIX. If Linux refuses, both fields stay 0 and the guard never fires.

### `Current`

<!--facts-->**Where** [stack_guard.cpp:34–37](../../../../../src/common/stack_guard.cpp#L34) · **Called by** `StackIsLow`, `StackRemaining` · **Calls** `Find` · **Runs in the tests** 11,255,841<!--/facts-->

Caches the answer per thread in a `thread_local const`, since the bounds of a thread's stack do not change. The first call on each thread costs a system query, later ones a thread-local access.

### `Remaining`

<!--facts-->**Where** [stack_guard.cpp:39–43](../../../../../src/common/stack_guard.cpp#L39) · **Called by** `StackIsLow`, `StackRemaining` · **Runs in the tests** 11,263,877<!--/facts-->

The distance from the current frame to the bottom. It uses `__builtin_frame_address(0)` and not the address of a local variable, because AddressSanitizer may move locals to a separate "fake stack".

### `StackRemaining`

<!--facts-->**Where** [stack_guard.cpp:47](../../../../../src/common/stack_guard.cpp#L47) · **Called by** `Parser::ParseExpr` · **Calls** `Current`, `Remaining` · **Runs in the tests** 14,460<!--/facts-->

`Remaining(Current())`.

### `StackIsLow`

<!--facts-->**Where** [stack_guard.cpp:49–52](../../../../../src/common/stack_guard.cpp#L49) · **Called by** `Binder::BindExpr`, `Binder::BindSelect`, `ExpressionEvaluator::Evaluate`, `Parser::Nesting::too_deep` · **Calls** `Current`, `Remaining` · **Runs in the tests** 11,241,925<!--/facts-->

True if less than a quarter is left. Cheap enough to call on every recursion: a thread-local read and a comparison.

**What it cannot do.** It assumes that one level of recursion, and everything called from it, fits in the last quarter: 128 KiB on a small macOS thread. In a debug build with sanitizers frames are several times larger, so that is the build to watch. Code that runs on a coroutine or a hand-made stack would give wrong answers.

**Tests:** deeply nested statements in `parser_test` and `sql_correctness_test`.
