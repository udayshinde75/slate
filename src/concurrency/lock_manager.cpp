#include "lock_manager.h"

#include "../common/macros.h"

#include <algorithm>
#include <string>

namespace slate {

LockManager::LockQueue* LockManager::GetTableQueue(table_oid_t table) {
  {
    std::shared_lock lock(table_map_latch_);
    auto it = table_queues_.find(table);
    if (it != table_queues_.end()) return it->second.get();
  }
  std::unique_lock lock(table_map_latch_);
  auto& slot = table_queues_[table];
  if (slot == nullptr) slot = std::make_unique<LockQueue>();
  return slot.get();
}

LockManager::LockQueue* LockManager::GetRowQueue(const RID& rid) {
  {
    std::shared_lock lock(row_map_latch_);
    auto it = row_queues_.find(rid);
    if (it != row_queues_.end()) return it->second.get();
  }
  std::unique_lock lock(row_map_latch_);
  auto& slot = row_queues_[rid];
  if (slot == nullptr) slot = std::make_unique<LockQueue>();
  return slot.get();
}

bool LockManager::CanGrant(const LockQueue& queue,
                           const std::list<LockRequest>::iterator& self) {
  bool reached_self = false;
  for (auto it = queue.requests.begin(); it != queue.requests.end(); ++it) {
    if (it == self) {
      reached_self = true;
      continue;
    }
    // Two independent reasons to wait, and BOTH must be checked:
    //
    //  * an incompatible GRANTED lock, wherever it sits in the queue. Position
    //    is irrelevant to a lock that is already held.
    //  * an incompatible request queued AHEAD of us. This is what stops a
    //    stream of readers starving a queued writer.
    //
    // Checking only the second is a real hazard: an upgrade is re-queued at the
    // front, so nothing sits ahead of it, and it would be granted while another
    // transaction still held a conflicting lock behind it in the list.
    const bool blocking_grant = it->granted;
    const bool ahead_of_us = !reached_self;
    if ((blocking_grant || ahead_of_us) && !AreLockModesCompatible(it->mode, self->mode)) {
      return false;
    }
  }
  return true;
}

Status LockManager::Acquire(Transaction* txn, LockMode mode, LockQueue* queue,
                            const std::string& describe, bool blocking) {
  {
    std::lock_guard lock(registry_latch_);
    active_txns_[txn->id()] = txn;
  }
  if (txn->IsAborted()) {
    return Status{StatusCode::kTxnAborted, "transaction " + std::to_string(txn->id()) +
                                              " is already aborted"};
  }
  // Two-phase locking: once a transaction has released anything it may never
  // acquire again, or serializability is lost.
  if (txn->state() == TxnState::kShrinking) {
    txn->Abort(AbortReason::kLockOnShrinking);
    return Status{StatusCode::kTxnAborted,
                  "transaction " + std::to_string(txn->id()) +
                      " tried to lock " + describe + " after releasing a lock"};
  }

  std::unique_lock lock(queue->latch);

  // Already held? Either a no-op or an upgrade.
  auto existing = std::find_if(queue->requests.begin(), queue->requests.end(),
                               [&](const LockRequest& r) { return r.txn_id == txn->id(); });
  if (existing != queue->requests.end() && existing->granted) {
    if (existing->mode == mode) return Status::Ok();
    if (!IsLockUpgrade(existing->mode, mode)) {
      return Status::InvalidArgument("cannot downgrade " + describe + " from " +
                                     std::string{LockModeName(existing->mode)} + " to " +
                                     std::string{LockModeName(mode)});
    }
    if (queue->upgrading != kInvalidTxnId) {
      // A second concurrent upgrade would deadlock with the first with no cycle
      // through distinct resources for a detector to find.
      txn->Abort(AbortReason::kUpgradeConflict);
      return Status{StatusCode::kTxnAborted,
                    "another transaction is already upgrading its lock on " + describe};
    }
    queue->upgrading = txn->id();
    // Drop the old grant and re-queue at the FRONT: an upgrade already holds a
    // conflicting lock, so making it wait behind newcomers could never succeed.
    queue->requests.erase(existing);
    queue->requests.push_front(LockRequest{txn->id(), mode, false});
  } else if (existing == queue->requests.end()) {
    queue->requests.push_back(LockRequest{txn->id(), mode, false});
  }

  auto self = std::find_if(queue->requests.begin(), queue->requests.end(),
                           [&](const LockRequest& r) { return r.txn_id == txn->id(); });

  bool granted;
  if (blocking) {
    waiters_.fetch_add(1, std::memory_order_relaxed);
    granted = queue->cv.wait_for(lock, timeout_, [&] {
      return txn->IsAborted() || CanGrant(*queue, self);
    });
    waiters_.fetch_sub(1, std::memory_order_relaxed);
  } else {
    // Non-blocking: one look, no wait. A caller using this is holding a latch,
    // and waiting under a latch is exactly what must not happen here.
    granted = CanGrant(*queue, self);
    if (!granted) {
      queue->requests.erase(self);
      if (queue->upgrading == txn->id()) queue->upgrading = kInvalidTxnId;
      queue->cv.notify_all();
      return Status{StatusCode::kLockTimeout,
                    "could not immediately acquire " + std::string{LockModeName(mode)} + " on " +
                        describe};
    }
  }

  if (txn->IsAborted()) {
    queue->requests.erase(self);
    if (queue->upgrading == txn->id()) queue->upgrading = kInvalidTxnId;
    queue->cv.notify_all();
    const bool deadlocked = txn->abort_reason() == AbortReason::kDeadlock;
    return Status{deadlocked ? StatusCode::kDeadlock : StatusCode::kTxnAborted,
                  "transaction " + std::to_string(txn->id()) + " aborted (" +
                      AbortReasonName(txn->abort_reason()) + ") while waiting for " + describe};
  }
  if (!granted) {
    queue->requests.erase(self);
    if (queue->upgrading == txn->id()) queue->upgrading = kInvalidTxnId;
    queue->cv.notify_all();
    txn->Abort(AbortReason::kLockTimeout);
    return Status{StatusCode::kLockTimeout,
                  "timed out waiting for " + std::string{LockModeName(mode)} + " on " + describe};
  }

  self->granted = true;
  if (queue->upgrading == txn->id()) queue->upgrading = kInvalidTxnId;
  // Granting one request can unblock others behind it (several S, say).
  queue->cv.notify_all();
  return Status::Ok();
}

Status LockManager::Release(Transaction* txn, LockQueue* queue, const std::string& describe) {
  std::unique_lock lock(queue->latch);
  auto it = std::find_if(queue->requests.begin(), queue->requests.end(),
                         [&](const LockRequest& r) { return r.txn_id == txn->id(); });
  if (it == queue->requests.end()) {
    return Status::NotFound("transaction " + std::to_string(txn->id()) + " holds no lock on " +
                            describe);
  }
  queue->requests.erase(it);
  queue->cv.notify_all();
  return Status::Ok();
}

void LockManager::ForEachQueue(const std::function<void(const LockQueue&)>& fn) const {
  std::shared_lock tables(table_map_latch_);
  std::shared_lock rows(row_map_latch_);
  for (const auto& [oid, queue] : table_queues_) {
    std::lock_guard latch(queue->latch);
    fn(*queue);
  }
  for (const auto& [rid, queue] : row_queues_) {
    std::lock_guard latch(queue->latch);
    fn(*queue);
  }
}

std::map<txn_id_t, std::set<txn_id_t>> LockManager::BuildWaitsForGraph() const {
  std::map<txn_id_t, std::set<txn_id_t>> graph;
  ForEachQueue([&](const LockQueue& queue) {
    for (const LockRequest& waiter : queue.requests) {
      if (waiter.granted) continue;
      for (const LockRequest& holder : queue.requests) {
        if (!holder.granted || holder.txn_id == waiter.txn_id) continue;
        if (!AreLockModesCompatible(holder.mode, waiter.mode)) {
          graph[waiter.txn_id].insert(holder.txn_id);
        }
      }
    }
  });
  return graph;
}

std::optional<txn_id_t> LockManager::FindCycleVictim() const {
  const auto graph = BuildWaitsForGraph();

  // Iterative DFS with an explicit stack, over nodes in ascending id order and
  // edges likewise (std::map and std::set already give that ordering), so the
  // same graph always yields the same victim.
  enum class Colour { kWhite, kGrey, kBlack };
  std::map<txn_id_t, Colour> colour;
  for (const auto& [node, _] : graph) colour[node] = Colour::kWhite;

  std::vector<txn_id_t> path;
  std::optional<txn_id_t> victim;

  const std::function<bool(txn_id_t)> visit = [&](txn_id_t node) -> bool {
    colour[node] = Colour::kGrey;
    path.push_back(node);

    auto edges = graph.find(node);
    if (edges != graph.end()) {
      for (const txn_id_t next : edges->second) {
        if (colour.count(next) == 0) continue;  // waits on a txn that holds nothing
        if (colour[next] == Colour::kGrey) {
          // Cycle: everything from `next` to the end of `path` is in it. Abort
          // the youngest, which has done the least work.
          auto start = std::find(path.begin(), path.end(), next);
          victim = *std::max_element(start, path.end());
          return true;
        }
        if (colour[next] == Colour::kWhite && visit(next)) return true;
      }
    }
    colour[node] = Colour::kBlack;
    path.pop_back();
    return false;
  };

  for (const auto& [node, _] : graph) {
    if (colour[node] == Colour::kWhite && visit(node)) break;
  }
  return victim;
}

bool LockManager::DetectAndBreakOnce() {
  const auto victim = FindCycleVictim();
  if (!victim.has_value()) return false;

  {
    // Held across Abort(): a transaction leaves the registry before it is
    // destroyed, so this is what keeps the pointer good.
    std::lock_guard lock(registry_latch_);
    auto it = active_txns_.find(*victim);
    if (it == active_txns_.end()) return false;
    it->second->Abort(AbortReason::kDeadlock);
  }
  deadlocks_broken_.fetch_add(1, std::memory_order_relaxed);

  // Wake every waiter: the victim must notice it was aborted, and whoever it
  // was blocking can now proceed.
  ForEachQueue([](const LockQueue& queue) {
    const_cast<LockQueue&>(queue).cv.notify_all();
  });
  return true;
}

void LockManager::StartDeadlockDetection(std::chrono::milliseconds interval) {
  if (detector_.joinable()) return;
  detector_ = std::jthread([this, interval](std::stop_token stop) {
    while (!stop.stop_requested()) {
      std::this_thread::sleep_for(interval);
      if (stop.stop_requested()) break;
      while (DetectAndBreakOnce()) {
        // Breaking one cycle can reveal another; keep going until clean.
      }
    }
  });
}

void LockManager::StopDeadlockDetection() {
  detector_.request_stop();
  if (detector_.joinable()) detector_.join();
}

Status LockManager::LockTable(Transaction* txn, LockMode mode, table_oid_t table) {
  SLATE_RETURN_IF_ERROR(
      Acquire(txn, mode, GetTableQueue(table), "table " + std::to_string(table)));
  txn->RecordTableLock(table, mode);
  return Status::Ok();
}

Status LockManager::UnlockTable(Transaction* txn, table_oid_t table) {
  // Releasing anything moves the transaction into its shrinking phase.
  if (txn->state() == TxnState::kGrowing) txn->set_state(TxnState::kShrinking);
  SLATE_RETURN_IF_ERROR(Release(txn, GetTableQueue(table), "table " + std::to_string(table)));
  txn->ForgetTableLock(table);
  return Status::Ok();
}

Status LockManager::LockRow(Transaction* txn, LockMode mode, table_oid_t table, const RID& rid) {
  // Multi-granularity: an intention lock on the table must already be held, or
  // a table-level locker could not tell that rows below are in use.
  const auto held = txn->table_locks();
  auto table_lock = held.find(table);
  if (table_lock == held.end()) {
    return Status::InvalidArgument("row lock on " + rid.ToString() +
                                   " requires an intention lock on table " +
                                   std::to_string(table));
  }
  const bool wants_write = mode == LockMode::kExclusive ||
                           mode == LockMode::kSharedIntentionExclusive;
  if (wants_write && table_lock->second == LockMode::kIntentionShared) {
    return Status::InvalidArgument("an X row lock needs IX or stronger on the table, not IS");
  }

  SLATE_RETURN_IF_ERROR(Acquire(txn, mode, GetRowQueue(rid), "row " + rid.ToString()));
  txn->RecordRowLock(rid, mode);
  return Status::Ok();
}

Status LockManager::TryLockRow(Transaction* txn, LockMode mode, table_oid_t table,
                               const RID& rid) {
  const auto held = txn->table_locks();
  auto table_lock = held.find(table);
  if (table_lock == held.end()) {
    return Status::InvalidArgument("row lock on " + rid.ToString() +
                                   " requires an intention lock on table " +
                                   std::to_string(table));
  }
  SLATE_RETURN_IF_ERROR(
      Acquire(txn, mode, GetRowQueue(rid), "row " + rid.ToString(), /*blocking=*/false));
  txn->RecordRowLock(rid, mode);
  return Status::Ok();
}

Status LockManager::UnlockRow(Transaction* txn, table_oid_t, const RID& rid) {
  if (txn->state() == TxnState::kGrowing) txn->set_state(TxnState::kShrinking);
  SLATE_RETURN_IF_ERROR(Release(txn, GetRowQueue(rid), "row " + rid.ToString()));
  txn->ForgetRowLock(rid);
  return Status::Ok();
}

Status LockManager::ReleaseAll(Transaction* txn) {
  {
    std::lock_guard lock(registry_latch_);
    active_txns_.erase(txn->id());
  }
  for (const auto& [rid, mode] : txn->row_locks()) {
    (void)Release(txn, GetRowQueue(rid), "row " + rid.ToString());
    txn->ForgetRowLock(rid);
  }
  for (const auto& [table, mode] : txn->table_locks()) {
    (void)Release(txn, GetTableQueue(table), "table " + std::to_string(table));
    txn->ForgetTableLock(table);
  }
  if (txn->state() == TxnState::kGrowing) txn->set_state(TxnState::kShrinking);
  return Status::Ok();
}

size_t LockManager::table_queue_count() const {
  std::shared_lock lock(table_map_latch_);
  return table_queues_.size();
}
size_t LockManager::row_queue_count() const {
  std::shared_lock lock(row_map_latch_);
  return row_queues_.size();
}
size_t LockManager::waiter_count() const {
  return waiters_.load(std::memory_order_relaxed);
}

}  // namespace slate
