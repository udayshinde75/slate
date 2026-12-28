# A use-after-free that a passing test was hiding

Found the day Linux became the tested target, by running ASan against code that had only ever been
run without it.

## The defect

`TransactionManager::Abort` erases the transaction from `active_`, and `active_` owns the objects --
so the erase destroys it. `txn` is dangling on return.

`RollbackIsIdempotentAcrossRepeatedAttempts` aborted twice and asserted the second attempt did no
further work. It passed. It was reading a freed object that happened to still hold plausible bytes,
and concluding from those bytes that the rollback had been correctly skipped.

**A test asserting idempotence was itself the use-after-free.** That is the worst shape a bug can
take: the assertion is right, the mechanism is undefined behaviour, and the result looks like
evidence of correctness.

## The fix, and the mistake inside the fix

First attempt:

```cpp
if (active_.find(txn->id()) == active_.end()) return ...;   // WRONG
```

ASan moved the report from `transaction_manager.cpp:99` to `transaction.h:61` -- **the guard was
itself the use-after-free it was meant to prevent.** A destroyed transaction cannot be asked
anything, including its own id.

The working version searches by **pointer**:

```cpp
for (const auto& [id, owned] : active_) {
  if (owned.get() == txn) { live = true; break; }
}
```

The map owns the objects, so a pointer still present is a pointer still alive, and a pointer that is
absent is never dereferenced. Linear rather than hashed, which is fine: the active set is small and
this runs once per abort.

**Verified by mutation.** Replacing `if (!live)` with `if (false)` restores
`heap-use-after-free ... in RollbackChain`. The guard is load-bearing.

## Why it went unnoticed for a phase

The `asan` preset previously built the "portable subset" on a platform that was not the supported
one, so it was treated as a smoke check rather than the real verification. Making Linux the target
turned that preset into the primary signal, and it produced a defect within minutes.

## The rule this leaves

`Commit` and `Abort` both destroy the transaction. One or the other, once. The lifetime is documented
on `Abort` in the header, and the pointer-based guard turns a violation into a returned Status rather
than undefined behaviour -- but a caller that keeps using the pointer for anything else is still on
its own. Handing out `Transaction*` at all is the underlying weakness; a handle that outlives the
object safely is worth considering when the connection layer lands.
