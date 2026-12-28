// The entire locking surface the heap needs.
//
// slate_concurrency already depends on slate_table, so the heap cannot depend
// back on LockManager without a cycle. It depends on this instead: four methods,
// implemented by an adapter that lives on the concurrency side.
//
// Same shape as LogFlushInterface, and for the same reason -- interface
// segregation with teeth. The heap needs to say "I am about to write this row";
// it has nothing to gain from knowing about lock modes, queues, or deadlocks.
#pragma once

#include <slate/status.h>

#include "../tuple/tuple.h"

namespace slate {

class RowLockInterface {
 public:
  virtual ~RowLockInterface() = default;

  // Intention locks on the table, taken before any row lock beneath it.
  virtual Status LockTableForRead() = 0;

  // Reading the WHOLE table, which is a different intent from reading one row.
  //
  // A point read takes IS here and does the real work with a row lock. A scan
  // has no single row to lock and must also exclude rows that do not exist yet,
  // so it needs a genuine table-level S -- which, unlike IS, conflicts with a
  // writer's IX. Collapsing the two is why scans were reading through
  // uncommitted writes.
  virtual Status LockTableForScan() = 0;
  virtual Status LockTableForWrite() = 0;

  virtual Status LockRowForRead(const RID& rid) = 0;
  virtual Status LockRowForWrite(const RID& rid) = 0;

  // Non-blocking. Returns kLockTimeout immediately rather than waiting.
  //
  // Exists so a caller holding a page latch can lock a row without ever
  // BLOCKING under that latch. Latches are not deadlock-detected, so a lock
  // wait beneath one is an undetectable hang -- the detector builds its
  // waits-for graph from lock queues, and a latch appears nowhere in it.
  //
  // Used on the insert path, where the row is brand new and therefore
  // uncontended by construction, so this succeeds. If it ever fails, the caller
  // must release the latch and retry rather than wait.
  virtual Status TryLockRowForWrite(const RID& rid) = 0;

  // READ COMMITTED releases a shared row lock as soon as the read is done;
  // stronger levels hold it to end of transaction. The heap simply reports that
  // the read finished and lets the isolation policy decide.
  virtual Status ReleaseRowAfterRead(const RID& rid) = 0;
};

}  // namespace slate
