#include "lock_manager.h"

#include "../common/macros.h"

#include <algorithm>
#include <string>

namespace slate {

namespace {

bool IsStrong(LockMode mode) noexcept {
  return mode != LockMode::kIntentionShared && mode != LockMode::kShared;
}

// Where this thread starts looking for a free reader slot. Different for each
// thread, so that they rarely try the same one.
size_t FirstSlot() noexcept {
  static std::atomic<size_t> next{0};
  thread_local const size_t mine = next.fetch_add(1, std::memory_order_relaxed);
  return mine;
}

}  // namespace

LockManager::LockQueue* LockManager::GetTableQueue(table_oid_t table) {
  std::atomic<TableEntry*>& bucket = table_buckets_[table % table_buckets_.size()];
  const auto find = [&]() -> LockQueue* {
    for (TableEntry* e = bucket.load(std::memory_order_acquire); e != nullptr; e = e->next) {
      if (e->table == table) return &e->queue;
    }
    return nullptr;
  };
  if (LockQueue* queue = find(); queue != nullptr) return queue;

  std::lock_guard lock(table_entries_latch_);
  if (LockQueue* queue = find(); queue != nullptr) return queue;   // just added
  auto entry = std::make_unique<TableEntry>();
  entry->table = table;
  entry->queue.readers = std::make_unique<ReaderSlots>();
  entry->next = bucket.load(std::memory_order_relaxed);
  bucket.store(entry.get(), std::memory_order_release);
  table_entries_.push_back(std::move(entry));
  return &table_entries_.back()->queue;
}

std::atomic<txn_id_t>* LockManager::TryShareWithoutQueue(txn_id_t txn, LockQueue* queue) {
  constexpr size_t kTries = 8;
  if (queue->strong.load(std::memory_order_seq_cst)) return nullptr;
  ReaderSlots& slots = *queue->readers;
  const size_t first = FirstSlot();
  for (size_t i = 0; i < kTries; ++i) {
    std::atomic<txn_id_t>& slot = slots[(first + i) % slots.size()].txn;
    txn_id_t expected = kInvalidTxnId;
    if (slot.load(std::memory_order_relaxed) != kInvalidTxnId ||
        !slot.compare_exchange_strong(expected, txn, std::memory_order_seq_cst)) {
      continue;
    }
    if (!queue->strong.load(std::memory_order_seq_cst)) return &slot;
    // Someone wants more, and may or may not have seen this slot. If it can be
    // taken back they had not, and this request belongs behind theirs. If not
    // they moved it into the queue, granted, and the lock is held.
    expected = txn;
    return slot.compare_exchange_strong(expected, kInvalidTxnId, std::memory_order_seq_cst)
               ? nullptr
               : &slot;
  }
  return nullptr;
}

void LockManager::MoveReadersToQueue(LockQueue* queue) {
  if (queue->readers == nullptr) return;
  for (ReaderSlot& slot : *queue->readers) {
    if (slot.txn.load(std::memory_order_seq_cst) == kInvalidTxnId) continue;
    const txn_id_t reader = slot.txn.exchange(kInvalidTxnId, std::memory_order_seq_cst);
    if (reader != kInvalidTxnId) {
      queue->requests.push_front(LockRequest{reader, LockMode::kShared, true});
    }
  }
}

void LockManager::UpdateStrong(LockQueue* queue) {
  if (queue->readers == nullptr) return;
  const bool strong = std::any_of(queue->requests.begin(), queue->requests.end(),
                                  [](const LockRequest& r) { return IsStrong(r.mode); });
  queue->strong.store(strong, std::memory_order_seq_cst);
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
  // On every way out, whatever became of the request.
  struct Updater {
    LockQueue* queue;
    ~Updater() { UpdateStrong(queue); }
  } update_strong{queue};
  if (IsStrong(mode)) {
    // From here on no reader takes a slot, and those who did are in the queue.
    //
    // Only when the flag was down. While it is up, whatever is in a slot belongs
    // to a reader about to take it back: moving that would hand out a shared lock
    // beside the exclusive one somebody may already hold.
    if (!queue->strong.exchange(true, std::memory_order_seq_cst)) MoveReadersToQueue(queue);
  }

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
  if (blocking && CanGrant(*queue, self)) {
    granted = true;
  } else if (blocking) {
    {
      std::lock_guard registry(registry_latch_);
      waiting_txns_[txn->id()] = txn;
    }
    waiters_.fetch_add(1, std::memory_order_relaxed);
    granted = queue->cv.wait_for(lock, timeout_, [&] {
      return txn->IsAborted() || CanGrant(*queue, self);
    });
    waiters_.fetch_sub(1, std::memory_order_relaxed);
    std::lock_guard registry(registry_latch_);
    waiting_txns_.erase(txn->id());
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
  UpdateStrong(queue);
  queue->cv.notify_all();
  return Status::Ok();
}

void LockManager::ForEachQueue(const std::function<void(const LockQueue&)>& fn) const {
  std::lock_guard tables(table_entries_latch_);
  std::shared_lock rows(row_map_latch_);
  for (const auto& entry : table_entries_) {
    std::lock_guard latch(entry->queue.latch);
    fn(entry->queue);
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
    // Held across Abort(): a transaction leaves the registry when its wait is
    // over, long before it is destroyed, so this is what keeps the pointer good.
    std::lock_guard lock(registry_latch_);
    auto it = waiting_txns_.find(*victim);
    if (it == waiting_txns_.end()) return false;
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
  LockQueue* queue = GetTableQueue(table);
  const auto held = txn->table_lock(table);
  // Only a first lock, and only while the transaction may still take one.
  // Everything else, errors included, is Acquire's business.
  if (mode == LockMode::kShared && !held.has_value() && txn->state() == TxnState::kGrowing) {
    if (auto* slot = TryShareWithoutQueue(txn->id(), queue); slot != nullptr) {
      txn->RecordTableLock(table, mode, slot);
      return Status::Ok();
    }
  }
  if (held.has_value() && held->slot != nullptr && held->mode == mode) return Status::Ok();
  if (held.has_value() && held->slot != nullptr) {
    // Acquire knows only the queue, and has to find there what is already held.
    // This lock alone, unless a writer moved it before: see Acquire.
    std::lock_guard latch(queue->latch);
    txn_id_t expected = txn->id();
    if (held->slot->compare_exchange_strong(expected, kInvalidTxnId,
                                            std::memory_order_seq_cst)) {
      queue->requests.push_front(LockRequest{txn->id(), LockMode::kShared, true});
    }
  }
  SLATE_RETURN_IF_ERROR(Acquire(txn, mode, queue, "table " + std::to_string(table)));
  txn->RecordTableLock(table, mode);
  return Status::Ok();
}

Status LockManager::ReleaseTable(Transaction* txn, table_oid_t table,
                                 std::atomic<txn_id_t>* slot) {
  // Still in its slot, nobody is waiting for it. Otherwise it was moved.
  txn_id_t expected = txn->id();
  if (slot != nullptr &&
      slot->compare_exchange_strong(expected, kInvalidTxnId, std::memory_order_seq_cst)) {
    return Status::Ok();
  }
  return Release(txn, GetTableQueue(table), "table " + std::to_string(table));
}

Status LockManager::UnlockTable(Transaction* txn, table_oid_t table) {
  // Releasing anything moves the transaction into its shrinking phase.
  if (txn->state() == TxnState::kGrowing) txn->set_state(TxnState::kShrinking);
  const auto held = txn->table_lock(table);
  SLATE_RETURN_IF_ERROR(ReleaseTable(txn, table, held.has_value() ? held->slot : nullptr));
  txn->ForgetTableLock(table);
  return Status::Ok();
}

Status LockManager::LockRow(Transaction* txn, LockMode mode, table_oid_t table, const RID& rid) {
  // Multi-granularity: an intention lock on the table must already be held, or
  // a table-level locker could not tell that rows below are in use.
  const auto table_lock = txn->table_lock(table);
  if (!table_lock.has_value()) {
    return Status::InvalidArgument("row lock on " + rid.ToString() +
                                   " requires an intention lock on table " +
                                   std::to_string(table));
  }
  const bool wants_write = mode == LockMode::kExclusive ||
                           mode == LockMode::kSharedIntentionExclusive;
  if (wants_write && table_lock->mode == LockMode::kIntentionShared) {
    return Status::InvalidArgument("an X row lock needs IX or stronger on the table, not IS");
  }

  SLATE_RETURN_IF_ERROR(Acquire(txn, mode, GetRowQueue(rid), "row " + rid.ToString()));
  txn->RecordRowLock(rid, mode);
  return Status::Ok();
}

Status LockManager::TryLockRow(Transaction* txn, LockMode mode, table_oid_t table,
                               const RID& rid) {
  const auto table_lock = txn->table_lock(table);
  if (!table_lock.has_value()) {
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
  for (const auto& [rid, mode] : txn->row_locks()) {
    (void)Release(txn, GetRowQueue(rid), "row " + rid.ToString());
    txn->ForgetRowLock(rid);
  }
  for (const auto& [table, held] : txn->TakeTableLocks()) {
    (void)ReleaseTable(txn, table, held.slot);
  }
  if (txn->state() == TxnState::kGrowing) txn->set_state(TxnState::kShrinking);
  return Status::Ok();
}

size_t LockManager::table_queue_count() const {
  std::lock_guard lock(table_entries_latch_);
  return table_entries_.size();
}
size_t LockManager::row_queue_count() const {
  std::shared_lock lock(row_map_latch_);
  return row_queues_.size();
}
size_t LockManager::waiter_count() const {
  return waiters_.load(std::memory_order_relaxed);
}

}  // namespace slate
