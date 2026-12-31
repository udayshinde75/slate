# `src/common/macros.h`

**Why it exists.** Two jobs that only the preprocessor can do well: assertions that report their own source text and location, and early return on error. **Depends on** `status.h`. **Used by** nearly every `.cpp` file.

## Assertions: three tiers

| Macro | Active when | Use for |
|---|---|---|
| `SLATE_CHECK(cond, msg)` | Always, release included | Corruption, and broken preconditions that would damage data |
| `SLATE_UNREACHABLE(msg)` | Always | A branch that cannot happen |
| `SLATE_ASSERT(cond, msg)` | `NDEBUG` not defined | Cheap checks of the programmer's own logic |
| `SLATE_DEBUG_INVARIANT(cond, msg)` | `SLATE_DEBUG_INVARIANTS` defined | Costly structural checks, on in the `debug`, `asan` and `ci` presets |

All of them end in `slate::detail::FailCheck`, defined in [`status.cpp`](status.cpp.md), which prints the condition, message and location and calls `std::abort`.

Three details are worth knowing for an interview:

- **`do { … } while (false)`** makes a multi-statement macro behave as one statement, so that `if (x) SLATE_CHECK(…); else …` parses.
- **`__builtin_expect`** (`SLATE_UNLIKELY`) tells the compiler which way the branch usually goes, so the failing path is moved out of the way of the instruction cache. C++20 has `[[unlikely]]`, which could replace it.
- **A disabled assertion does not evaluate its condition.** `SLATE_ASSERT(f(), "…")` never calls `f` in a release build, so a condition must have no side effects.

`SLATE_INVARIANTS_ENABLED` lets code skip the preparation for an expensive check. It evaluates to 0 or 1.

## Error propagation

`SLATE_RETURN_IF_ERROR(expr)` evaluates `expr` once, and returns the status if it failed. The variable is declared in the `if` statement, so it cannot collide with one outside.

`SLATE_ASSIGN_OR_RETURN(lhs, rexpr)` evaluates `rexpr`, returns its status if it failed, and otherwise moves the value into `lhs`:

```cpp
SLATE_ASSIGN_OR_RETURN(auto file, FileHandle::Open(path, flags));
// becomes, roughly:
auto tmp7 = FileHandle::Open(path, flags);
if (!tmp7.ok()) return std::move(tmp7).status();
auto file = std::move(tmp7).value();
```

`__COUNTER__` gives each use its own temporary, and the two-step `SLATE_CONCAT` is needed because `##` does not expand its arguments. Since the macro is three statements, it cannot be the body of an `if` without braces: only the first statement would be conditional. The compiler does not catch that. A comma inside `lhs`, as in `std::pair<int, int> x`, also breaks it; use `auto`.

The macros work in functions that return `Status` or any `Result<U>`, because both can be built from a `Status`.

`SLATE_DISALLOW_COPY` and `SLATE_DISALLOW_MOVE` delete the corresponding operations. Most classes in Slate write that out instead.

**Alternatives.** Exceptions would make the propagation invisible. C++23's `std::expected` offers `and_then`, but loops and early returns read better with the macro. Compiler extensions such as statement expressions would allow `auto x = TRY(f());`, and are not standard.

**Tests.** `status_test.cpp` covers both propagation macros. Coverage reports 0% for this header because its code is counted where the macros are used, and because the failing paths abort.
