# `include/slate/status.h`

**Why it exists.** Slate reports failure by returning it. This header defines the two types that do so: `Status` (it worked, or here is why not) and `Result<T>` (a `T`, or a `Status`). Nearly every function in the engine returns one of them. The out-of-line parts are in [`src/common/status.cpp`](../../src/common/status.cpp.md), and the macros that make them pleasant to use are in [`src/common/macros.h`](../../src/common/macros.h.md).

**Depends on** the standard library only. **Used by** everything.

**Decision: return values, not exceptions.** *Verified:* the header says "Anything the *user* can cause is a Status, not an exception. A syntax error is a normal Tuesday." Slate itself throws nothing. *Consequences:* every fallible call is visible in the source, `[[nodiscard]]` makes ignoring one a warning, and a failure costs about as much as a success. *Cost:* the standard library still throws `std::bad_alloc`, and almost nothing catches it, so running out of memory ends the process. The alternatives, and when they would be better, are in [chapter 19](../../../19_architecture_and_design_decisions.md).

## Types

### `StatusCode`

<!--facts-->**Where** [status.h:21–52](../../../../../include/slate/status.h#L21)<!--/facts-->

Twenty-three codes in four groups: user errors, transactional outcomes, resource limits, and fatal conditions. The grouping is only in the comments, apart from `IsFatalCode`. Some codes describe features that do not exist: nothing returns `kTooManyConnections` or `kSerializationFailure`.

### `Status`

<!--facts-->**Where** [status.h:63–119](../../../../../include/slate/status.h#L63)<!--/facts-->

**Purpose.** A success flag that is almost free, with room for a message when something fails.

**Data member.** `std::unique_ptr<State> state_`, where null means OK. So a `Status` is one pointer wide, creating and testing an OK one touches no memory beyond that pointer, and only failures allocate. A `Status` holding a code and a `std::string` directly would be about 32 bytes, returned through memory from every call.

**Invariant.** `state_` is null exactly when the status is OK. The constructor keeps it so by treating `kOk` as "no state", whatever the message.

**Copying and moving.** The copy operations are written by hand, since `unique_ptr` cannot be copied; they duplicate the message. The move operations are defaulted, which leaves the source OK. That is worth remembering: a moved-from error reads as success.

**Threads.** No synchronisation. A `Status` shared between threads needs a lock, as `Engine::failure_latch_` provides.

### `Status::State`

<!--facts-->**Where** [status.h:114–117](../../../../../include/slate/status.h#L114)<!--/facts-->

The code and the message of a failure. Private, and only ever reached through the pointer.

### `Result`

<!--facts-->**Where** [status.h:128–179](../../../../../include/slate/status.h#L128)<!--/facts-->

**Purpose.** A value or the reason there is none, shaped like C++23's `std::expected` so that a later change is mechanical.

**Data members.** `Status status_` and `std::optional<T> value_`. The optional alone decides `ok()`. The status is OK whenever there is a value.

**Invariants.** Exactly one of the two carries information. Building a `Result` from an OK `Status` would break that, so the constructor turns it into a `kInternalError`.

**Copying.** Deleted. Many results hold types that can only move, and an accidental copy of a large result is a cost nobody sees. Moving is defaulted.

**Alternatives.** A `std::variant<T, Status>` would be smaller, since it does not store both. The present form is simpler and keeps `status()` valid on success too.

## Functions

| Function | Defined | What it does |
|---|---|---|
| `Status::Status` | [status.h:65](../../../../../include/slate/status.h#L65), [status.h:71](../../../../../include/slate/status.h#L71) | Default: OK, no allocation. With a code and message: allocates a `State` unless the code is `kOk`. Copy: duplicates. Move: steals. |
| `Status::operator=` | [status.h:72](../../../../../include/slate/status.h#L72) | Copy assignment guards against self-assignment; move is defaulted. |
| `Status::~Status` | [status.h:73](../../../../../include/slate/status.h#L73) | Frees the state, if any. |
| `Status::Ok` | [status.h:75](../../../../../include/slate/status.h#L75) | A named way to write an OK status. |
| `Status::Corruption` | [status.h:79](../../../../../include/slate/status.h#L79) | Builds a `kCorruption`: the data is not what was written. Fatal. |
| `Status::IoError` | [status.h:80](../../../../../include/slate/status.h#L80) | Builds a `kIoError`: a system call failed. Fatal. |
| `Status::NotFound` | [status.h:81](../../../../../include/slate/status.h#L81) | Builds a `kNotFound`. |
| `Status::AlreadyExists` | [status.h:82](../../../../../include/slate/status.h#L82) | Builds a `kAlreadyExists`. |
| `Status::InvalidArgument` | [status.h:83](../../../../../include/slate/status.h#L83) | Builds a `kInvalidArgument`. |
| `Status::TypeMismatch` | [status.h:84](../../../../../include/slate/status.h#L84) | Builds a `kTypeMismatch`. |
| `Status::OutOfRange` | [status.h:85](../../../../../include/slate/status.h#L85) | Builds a `kOutOfRange`. |
| `Status::NotImplemented` | [status.h:86](../../../../../include/slate/status.h#L86) | Builds a `kNotImplemented`. |
| `Status::Internal` | [status.h:87](../../../../../include/slate/status.h#L87) | Builds a `kInternalError`: Slate broke its own rules. Fatal. |
| `Status::OutOfMemory` | [status.h:88](../../../../../include/slate/status.h#L88) | Builds a `kOutOfMemory`. |
| `Status::ok` | [status.h:90](../../../../../include/slate/status.h#L90) | One comparison with null. |
| `Status::operator bool` | [status.h:91](../../../../../include/slate/status.h#L91) | Same as `ok()`. `explicit`, so a status cannot slip into arithmetic. |
| `Status::code` | [status.h:93–95](../../../../../include/slate/status.h#L93) | The code, or `kOk`. |
| `Status::message` | [status.h:96–98](../../../../../include/slate/status.h#L96) | A view of the message, valid as long as the status is. Empty when OK. |
| `Status::IsFatal` | [status.h:99](../../../../../include/slate/status.h#L99) | Whether the code is one after which the database must stop. |
| `Status::Is` | [status.h:100](../../../../../include/slate/status.h#L100) | Whether the code is the given one. |
| `Status::operator==` | [status.h:109–111](../../../../../include/slate/status.h#L109) | Compares codes only, not messages. |
| `Result::Result` | [status.h:132](../../../../../include/slate/status.h#L132), [status.h:133–139](../../../../../include/slate/status.h#L133), [status.h:141](../../../../../include/slate/status.h#L141), [status.h:143](../../../../../include/slate/status.h#L143) | From a value, from a status, or by moving. The two converting constructors are implicit on purpose, so a function can write `return value;` or `return Status::NotFound(...)`. |
| `Result::Result<T>` | [status.h:132](../../../../../include/slate/status.h#L132), [status.h:133–139](../../../../../include/slate/status.h#L133), [status.h:141](../../../../../include/slate/status.h#L141), [status.h:143](../../../../../include/slate/status.h#L143) | The same constructors, as the compiler names them. |
| `Result::operator=` | [status.h:142](../../../../../include/slate/status.h#L142), [status.h:144](../../../../../include/slate/status.h#L144) | Move only. |
| `Result::ok` | [status.h:146](../../../../../include/slate/status.h#L146) | Whether there is a value. |
| `Result::operator bool` | [status.h:147](../../../../../include/slate/status.h#L147) | Same as `ok()`. |
| `Result::status` | [status.h:149](../../../../../include/slate/status.h#L149), [status.h:150](../../../../../include/slate/status.h#L150) | The status. The `&&` overload moves it out, which is what the macros use. |
| `Result::operator->` | [status.h:161](../../../../../include/slate/status.h#L161), [status.h:162](../../../../../include/slate/status.h#L162) | Access to a member of the value, checked. |
| `Result::operator*` | [status.h:163](../../../../../include/slate/status.h#L163), [status.h:164](../../../../../include/slate/status.h#L164), [status.h:165](../../../../../include/slate/status.h#L165) | The value, checked. |

### `IsFatalCode`

<!--facts-->**Where** [status.h:58–61](../../../../../include/slate/status.h#L58) · **Called by** `Status::IsFatal` · **Runs in the tests** 8<!--/facts-->

True for `kCorruption`, `kIoError` and `kInternalError`. A `constexpr` function over an enum, with no other effect.

**What to know.** The comment says the database "must refuse further work" after such a code. The function only classifies; the refusing is done by `Engine::Fail` and by callers that check. `kDiskFull` is not fatal here, although a failed log write stops the log just the same.

### `Result::value`

<!--facts-->**Where** [status.h:157](../../../../../include/slate/status.h#L157), [status.h:158](../../../../../include/slate/status.h#L158), [status.h:159](../../../../../include/slate/status.h#L159) · **Called by** `AggregateExecutor::Init`, `AggregateExecutor::Next`, `AggregateState::Add`, `AggregateState::Merge`, `AppendHashKey`, `ApplyToIndexes`, `BPlusTree::Begin`, `BPlusTree::CountPages`, `BPlusTree::Create` and 230 more · **Runs in the tests** 10,213,752<!--/facts-->

Returns the value, by reference or, on a temporary, by moving it out.

- **Precondition:** `ok()`. If not, `Require` calls `FailUnwrap`, which prints the status and aborts, in release builds too.
- **Why abort?** *Verified:* the comment tells of a test that read a failed result and passed, because an empty `std::optional` handed back garbage. A wrong value is worse than a stop.
- **Cost:** one predictable branch per access.
- **Common mistake:** `const auto& x = f().value();` on a temporary. The `&&` overload returns `T&&`, which refers into the temporary, so `x` dangles once the statement ends. Write `auto x = f().value();`, or keep the result in a variable.

### `Result::value_or`

<!--facts-->**Where** [status.h:168–170](../../../../../include/slate/status.h#L168) · **Called by** no call found in the engine, tools or benchmarks · **Runs in the tests** not measured<!--/facts-->

The value, or a fallback converted to `T`. Copies the value, so `T` must be copyable.

### `Result::Require`

<!--facts-->**Where** [status.h:173–175](../../../../../include/slate/status.h#L173) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `FailUnwrap` · **Runs in the tests** 17,276,014<!--/facts-->

The private check behind every accessor. Kept separate so that the common path stays small enough to inline, with the failure path in a function that never returns.

## Tests

`tests/unit/common/status_test.cpp` covers OK and failed statuses, copying, moving, context, both macros, and that reading a failed result aborts.

## Possible improvements

- Make `StatusCode` groups queryable (`IsRetryable` for deadlocks and lock timeouts would be useful to callers).
- Mark `Status`'s moved-from state in debug builds, so using it is caught.
