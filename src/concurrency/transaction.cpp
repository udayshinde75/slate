#include "transaction.h"

namespace slate {

const char* IsolationLevelName(IsolationLevel level) noexcept {
  switch (level) {
    case IsolationLevel::kReadUncommitted: return "READ UNCOMMITTED";
    case IsolationLevel::kReadCommitted:   return "READ COMMITTED";
    case IsolationLevel::kRepeatableRead:  return "REPEATABLE READ";
    case IsolationLevel::kSerializable:    return "SERIALIZABLE";
  }
  return "UNKNOWN";
}

const char* TxnStateName(TxnState state) noexcept {
  switch (state) {
    case TxnState::kGrowing:   return "GROWING";
    case TxnState::kShrinking: return "SHRINKING";
    case TxnState::kCommitted: return "COMMITTED";
    case TxnState::kAborted:   return "ABORTED";
  }
  return "UNKNOWN";
}

const char* AbortReasonName(AbortReason reason) noexcept {
  switch (reason) {
    case AbortReason::kNone:            return "none";
    case AbortReason::kDeadlock:        return "deadlock";
    case AbortReason::kLockTimeout:     return "lock timeout";
    case AbortReason::kUpgradeConflict: return "upgrade conflict";
    case AbortReason::kLockOnShrinking: return "lock acquired while shrinking";
  }
  return "unknown";
}

const char* LockModeName(LockMode mode) noexcept {
  switch (mode) {
    case LockMode::kIntentionShared:          return "IS";
    case LockMode::kIntentionExclusive:       return "IX";
    case LockMode::kShared:                   return "S";
    case LockMode::kSharedIntentionExclusive: return "SIX";
    case LockMode::kExclusive:                return "X";
  }
  return "?";
}

//        IS   IX   S   SIX   X
//   IS    Y    Y   Y    Y    N
//   IX    Y    Y   N    N    N
//   S     Y    N   Y    N    N
//   SIX   Y    N   N    N    N
//   X     N    N   N    N    N
bool AreLockModesCompatible(LockMode held, LockMode requested) noexcept {
  switch (held) {
    case LockMode::kIntentionShared:
      return requested != LockMode::kExclusive;
    case LockMode::kIntentionExclusive:
      return requested == LockMode::kIntentionShared ||
             requested == LockMode::kIntentionExclusive;
    case LockMode::kShared:
      return requested == LockMode::kIntentionShared || requested == LockMode::kShared;
    case LockMode::kSharedIntentionExclusive:
      return requested == LockMode::kIntentionShared;
    case LockMode::kExclusive:
      return false;
  }
  return false;
}

bool IsLockUpgrade(LockMode from, LockMode to) noexcept {
  if (from == to) return false;
  switch (from) {
    case LockMode::kIntentionShared:
      return to == LockMode::kShared || to == LockMode::kIntentionExclusive ||
             to == LockMode::kSharedIntentionExclusive || to == LockMode::kExclusive;
    case LockMode::kShared:
    case LockMode::kIntentionExclusive:
      return to == LockMode::kSharedIntentionExclusive || to == LockMode::kExclusive;
    case LockMode::kSharedIntentionExclusive:
      return to == LockMode::kExclusive;
    case LockMode::kExclusive:
      return false;  // already the strongest
  }
  return false;
}

}  // namespace slate
