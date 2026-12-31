# `src/concurrency/transaction.cpp`

**Why it exists.** Names, and the two tables that decide about locks.

### `AreLockModesCompatible`

<!--facts-->**Where** [transaction.cpp:53–68](../../../../../src/concurrency/transaction.cpp#L53) · **Called by** `LockManager::BuildWaitsForGraph`, `LockManager::CanGrant` · **Runs in the tests** 124,242<!--/facts-->

May two transactions hold these modes at once?

| | IS | IX | S | SIX | X |
|---|---|---|---|---|---|
| **IS** | yes | yes | yes | yes | no |
| **IX** | yes | yes | no | no | no |
| **S** | yes | no | yes | no | no |
| **SIX** | yes | no | no | no | no |
| **X** | no | no | no | no | no |

How to derive it: `S` reads all rows, `X` writes all, `IX` writes *some*. `IX` with `IX` is allowed, because the row locks decide whether they meet. `S` with `IX` is not: someone reading everything must not meet someone writing something.

### `IsLockUpgrade`

<!--facts-->**Where** [transaction.cpp:70–85](../../../../../src/concurrency/transaction.cpp#L70) · **Called by** `LockManager::Acquire` · **Runs in the tests** 1,242<!--/facts-->

Whether one mode is stronger than another. `IX` and `S` are not comparable; whoever needs both takes `SIX`.

| Function | Defined | What it does |
|---|---|---|
| `IsolationLevelName`, `TxnStateName`, `AbortReasonName`, `LockModeName` | [transaction.cpp:5–13](../../../../../src/concurrency/transaction.cpp#L5), [transaction.cpp:15–23](../../../../../src/concurrency/transaction.cpp#L15), [transaction.cpp:25–34](../../../../../src/concurrency/transaction.cpp#L25), [transaction.cpp:36–45](../../../../../src/concurrency/transaction.cpp#L36) | Names for messages. |

## Tests

`LockModes.*` checks the tables entry by entry.
