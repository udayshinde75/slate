#include "table_heap.h"

#include "../../common/macros.h"

namespace slate {

Result<TableHeap> TableHeap::Create(BufferPoolManager* pool, LogManager* log, TxnContext* txn) {
  SLATE_ASSIGN_OR_RETURN(auto guard, pool->NewPage(PageType::kHeap));
  const page_id_t first = guard.page_id();
  SlottedPage::Initialize(guard.mutable_data(), first, kInvalidPageId);

  // The slotted layout is applied in memory; AllocatePage only wrote a zeroed
  // page. Without a record for it, recovery restores an addressable page with
  // no layout, and the first insert into the recovered table fails.
  //
  // Logged as a link with no predecessor: the record's job is to make redo
  // format the page, and kNewPage already does exactly that.
  if (log != nullptr && txn != nullptr) {
    LogRecord record = LogRecord::LinkPage(txn->txn_id, txn->prev_lsn, first, kInvalidPageId);
    SLATE_ASSIGN_OR_RETURN(const lsn_t lsn, log->Append(record));
    txn->prev_lsn = lsn;
    PageHeader header = PageHeader::Decode(guard.mutable_data());
    header.lsn = lsn;
    header.Encode(guard.mutable_data());
    SealPage(guard.mutable_data(), first);
  }
  guard.Drop();

  TableHeap heap{pool, first};
  heap.set_log(log);
  return heap;
}

TableHeap TableHeap::Open(BufferPoolManager* pool, page_id_t first_page_id) {
  return TableHeap{pool, first_page_id};
}

// Appends a record and stamps its LSN into the page, with the write latch still
// held by the caller.
//
// The mutation happens in memory BEFORE the record is appended, which looks
// like a write-ahead violation but is not. The rule governs when a page may
// reach DISK, not when it may change in memory: the buffer pool refuses to
// write any page whose LSN exceeds the flushed LSN, so the log always reaches
// stable storage first. Doing it in this order is what lets the record name the
// slot the tuple actually landed in.
Status TableHeap::LogAndStamp(LogRecord record, TxnContext* txn,
                              std::span<std::byte> page_bytes, page_id_t page_id) {
  if (log_ == nullptr || txn == nullptr) return Status::Ok();

  SLATE_ASSIGN_OR_RETURN(const lsn_t lsn, log_->Append(record));
  txn->prev_lsn = lsn;

  PageHeader header = PageHeader::Decode(page_bytes);
  header.lsn = lsn;
  header.Encode(page_bytes);
  SealPage(page_bytes, page_id);
  return Status::Ok();
}

namespace {

// Intention lock first, always. A row lock without one above it is invisible to
// anyone locking the whole table, which is the entire point of the hierarchy.
Status LockForWrite(TxnContext* txn, const RID& rid) {
  if (txn == nullptr || txn->locks == nullptr) return Status::Ok();
  SLATE_RETURN_IF_ERROR(txn->locks->LockTableForWrite());
  return txn->locks->LockRowForWrite(rid);
}

Status LockTableForWriteOnly(TxnContext* txn) {
  if (txn == nullptr || txn->locks == nullptr) return Status::Ok();
  return txn->locks->LockTableForWrite();
}

}  // namespace

Result<RID> TableHeap::InsertTuple(TupleRef tuple, TxnContext* txn) {
  if (tuple.size() > kSlotLengthMask) {
    // Large values belong in an overflow chain; see the note in docs/design/02.
    // Until that exists, refuse rather than silently truncate.
    return Status::OutOfRange("tuple of " + std::to_string(tuple.size()) +
                              " bytes exceeds the single-page limit; overflow pages are not "
                              "implemented yet");
  }

  // The row does not exist yet, so there is nothing to row-lock until it is
  // placed. The intention lock is taken up front because it also guards the
  // page chain against a concurrent table-level locker.
  SLATE_RETURN_IF_ERROR(LockTableForWriteOnly(txn));

  page_id_t page_id = insert_hint_.load(std::memory_order_relaxed);
  if (page_id == kInvalidPageId) page_id = first_page_id_;

  for (int attempt = 0; attempt < 2; ++attempt) {
    while (page_id != kInvalidPageId) {
      SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageWrite(page_id, AccessType::kLookup));
      SlottedPage page{guard.mutable_data()};

      auto slot = page.Insert(tuple.bytes());
      if (slot.ok()) {
        const RID rid{page_id, slot.value()};
        if (txn != nullptr && txn->locks != nullptr) {
          // The page write latch is HELD here. A blocking lock acquisition
          // beneath a latch is an undetectable hang -- the deadlock detector
          // reads lock queues, and a latch appears in none of them. The row is
          // brand new, so nobody can hold a conflicting lock and this always
          // succeeds; if that ever changes, failing fast is the correct
          // behaviour rather than waiting.
          SLATE_RETURN_IF_ERROR(txn->locks->TryLockRowForWrite(rid));
        }
        SLATE_RETURN_IF_ERROR(LogAndStamp(
            LogRecord::Insert(txn ? txn->txn_id : kInvalidTxnId,
                              txn ? txn->prev_lsn : kInvalidLsn, rid, tuple.bytes()),
            txn, guard.mutable_data(), page_id));
        insert_hint_.store(page_id, std::memory_order_relaxed);
        return rid;
      }
      if (slot.status().code() != StatusCode::kOutOfRange) return std::move(slot).status();

      const page_id_t next = page.next_page();
      if (next != kInvalidPageId) {
        page_id = next;
        continue;
      }

      // End of the chain: extend it. The new page is linked from this one while
      // this page's write latch is still held, so two concurrent inserters
      // cannot both append a tail.
      SLATE_ASSIGN_OR_RETURN(auto fresh, pool_->NewPage(PageType::kHeap));
      const page_id_t fresh_id = fresh.page_id();
      SlottedPage::Initialize(fresh.mutable_data(), fresh_id, kInvalidPageId);
      SlottedPage fresh_page{fresh.mutable_data()};
      SLATE_ASSIGN_OR_RETURN(const slot_id_t placed, fresh_page.Insert(tuple.bytes()));
      const RID fresh_rid{fresh_id, placed};
      if (txn != nullptr && txn->locks != nullptr) {
        // Two latches held here (this page and the fresh one). Same rule.
        SLATE_RETURN_IF_ERROR(txn->locks->TryLockRowForWrite(fresh_rid));
      }
      SLATE_RETURN_IF_ERROR(LogAndStamp(
          LogRecord::Insert(txn ? txn->txn_id : kInvalidTxnId,
                            txn ? txn->prev_lsn : kInvalidLsn, fresh_rid, tuple.bytes()),
          txn, fresh.mutable_data(), fresh_id));
      // Linking the new page mutates THIS page, so it needs its own record and
      // its own LSN stamp. Without it the successor exists on disk but nothing
      // points at it, and every row on it is unreachable after a crash.
      page.set_next_page(fresh_id);
      SLATE_RETURN_IF_ERROR(LogAndStamp(
          LogRecord::LinkPage(txn ? txn->txn_id : kInvalidTxnId,
                              txn ? txn->prev_lsn : kInvalidLsn, page_id, fresh_id),
          txn, guard.mutable_data(), page_id));
      insert_hint_.store(fresh_id, std::memory_order_relaxed);
      return RID{fresh_id, placed};
    }
    // The hint pointed at a full tail. Restart from the head once: another
    // thread may have freed space earlier in the chain.
    page_id = first_page_id_;
  }
  return Status::Internal("insert failed to find or create a page with room");
}

Result<Tuple> TableHeap::GetTuple(RID rid, TxnContext* txn) const {
  if (!rid.IsValid()) return Status::InvalidArgument("invalid RID");

  if (txn != nullptr && txn->locks != nullptr) {
    SLATE_RETURN_IF_ERROR(txn->locks->LockTableForRead());
    SLATE_RETURN_IF_ERROR(txn->locks->LockRowForRead(rid));
  }

  SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(rid.page_id, AccessType::kLookup));
  ConstSlottedPage page{guard.data()};

  if (rid.slot_id >= page.slot_count()) {
    return Status::NotFound("no slot " + std::to_string(rid.slot_id) + " on page " +
                            std::to_string(rid.page_id));
  }
  if (page.State(rid.slot_id) == SlotState::kForwarded) {
    SLATE_ASSIGN_OR_RETURN(const RID target, page.Forward(rid.slot_id));
    guard.Drop();  // release before chasing, so the hop never holds two pins
    SLATE_ASSIGN_OR_RETURN(auto target_guard,
                           pool_->FetchPageRead(target.page_id, AccessType::kLookup));
    ConstSlottedPage target_page{target_guard.data()};
    SLATE_ASSIGN_OR_RETURN(auto bytes, target_page.Get(target.slot_id));
    return Tuple::Copy(bytes);
  }

  SLATE_ASSIGN_OR_RETURN(auto bytes, page.Get(rid.slot_id));
  Tuple result = Tuple::Copy(bytes);
  if (txn != nullptr && txn->locks != nullptr) {
    // READ COMMITTED drops the lock here; stronger levels keep it.
    SLATE_RETURN_IF_ERROR(txn->locks->ReleaseRowAfterRead(rid));
  }
  return result;
}

Status TableHeap::UpdateTuple(RID rid, TupleRef tuple, TxnContext* txn) {
  if (!rid.IsValid()) return Status::InvalidArgument("invalid RID");
  if (tuple.size() > kSlotLengthMask) return Status::OutOfRange("tuple too large for a page");

  SLATE_RETURN_IF_ERROR(LockForWrite(txn, rid));

  SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageWrite(rid.page_id, AccessType::kLookup));
  SlottedPage page{guard.mutable_data()};

  if (rid.slot_id >= page.slot_count()) return Status::NotFound("no such slot");
  const SlotState state = page.State(rid.slot_id);
  if (state == SlotState::kEmpty || state == SlotState::kTombstone) {
    return Status::NotFound("row " + rid.ToString() + " does not exist");
  }

  // Capture the before-image while the row is still intact: undo needs it, and
  // after the update it is gone.
  Tuple before;
  if (txn != nullptr && state == SlotState::kNormal) {
    SLATE_ASSIGN_OR_RETURN(auto existing, page.Get(rid.slot_id));
    before = Tuple::Copy(existing);
  }

  // Every physical copy of a forwarded row must carry kFlagForwardTarget, or a
  // scan will return the row twice: once via the forward pointer at its stable
  // RID, and again when it walks over the physical copy. Re-stamping the flag
  // on every write is what keeps that invariant true across repeated updates.
  Tuple marked = Tuple::Copy(tuple.bytes());
  {
    TupleHeader h = marked.header();
    h.flags |= kFlagForwardTarget;
    marked.SetHeader(h);
  }

  if (state == SlotState::kForwarded) {
    // Already living elsewhere. Try to update the target in place; if it no
    // longer fits, place a fresh copy and re-point THIS slot at it, so the
    // chain stays exactly one hop long.
    SLATE_ASSIGN_OR_RETURN(const RID target, page.Forward(rid.slot_id));

    if (target.page_id == rid.page_id) {
      // The target lives on this very page. Re-fetching a write latch we
      // already hold would deadlock on the page's shared_mutex, so operate
      // through the guard in hand.
      Status in_place = page.Update(target.slot_id, marked.bytes());
      if (in_place.ok()) return Status::Ok();
      if (in_place.code() != StatusCode::kOutOfRange) return in_place;
      SLATE_RETURN_IF_ERROR(page.Delete(target.slot_id));
    } else {
      SLATE_ASSIGN_OR_RETURN(auto tguard, pool_->FetchPageWrite(target.page_id));
      SlottedPage tpage{tguard.mutable_data()};
      Status in_place = tpage.Update(target.slot_id, marked.bytes());
      if (in_place.ok()) return Status::Ok();
      if (in_place.code() != StatusCode::kOutOfRange) return in_place;
      SLATE_RETURN_IF_ERROR(tpage.Delete(target.slot_id));
    }

    // Release before inserting: InsertTuple may need to latch this same page.
    guard.Drop();
    SLATE_ASSIGN_OR_RETURN(const RID relocated, InsertTuple(marked));
    SLATE_ASSIGN_OR_RETURN(auto reguard, pool_->FetchPageWrite(rid.page_id));
    SlottedPage repage{reguard.mutable_data()};
    return repage.SetForward(rid.slot_id, relocated);
  }

  Status in_place = page.Update(rid.slot_id, tuple.bytes());
  if (in_place.ok()) {
    return LogAndStamp(LogRecord::Update(txn ? txn->txn_id : kInvalidTxnId,
                                         txn ? txn->prev_lsn : kInvalidLsn, rid,
                                         before.bytes(), tuple.bytes()),
                       txn, guard.mutable_data(), rid.page_id);
  }
  if (in_place.code() != StatusCode::kOutOfRange) return in_place;

  // Does not fit here. Move it and leave a forward pointer, which is what keeps
  // `rid` -- and every index entry holding it -- valid.
  //
  // Release this page's latch before inserting: InsertTuple may need to latch
  // this very page, and re-entering a held write latch would self-deadlock.
  guard.Drop();
  SLATE_ASSIGN_OR_RETURN(const RID relocated, InsertTuple(marked));

  SLATE_ASSIGN_OR_RETURN(auto reguard, pool_->FetchPageWrite(rid.page_id));
  SlottedPage repage{reguard.mutable_data()};
  return repage.SetForward(rid.slot_id, relocated);
}

Status TableHeap::DeleteTuple(RID rid, TxnContext* txn) {
  if (!rid.IsValid()) return Status::InvalidArgument("invalid RID");
  SLATE_RETURN_IF_ERROR(LockForWrite(txn, rid));

  SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageWrite(rid.page_id, AccessType::kLookup));
  SlottedPage page{guard.mutable_data()};

  if (rid.slot_id >= page.slot_count()) return Status::NotFound("no such slot");
  if (page.State(rid.slot_id) == SlotState::kForwarded) {
    SLATE_ASSIGN_OR_RETURN(const RID target, page.Forward(rid.slot_id));
    SLATE_RETURN_IF_ERROR(page.Delete(rid.slot_id));
    SLATE_ASSIGN_OR_RETURN(auto tguard, pool_->FetchPageWrite(target.page_id));
    SlottedPage tpage{tguard.mutable_data()};
    return tpage.Delete(target.slot_id);
  }

  Tuple before;
  if (txn != nullptr) {
    SLATE_ASSIGN_OR_RETURN(auto existing, page.Get(rid.slot_id));
    before = Tuple::Copy(existing);
  }
  SLATE_RETURN_IF_ERROR(page.Delete(rid.slot_id));
  return LogAndStamp(LogRecord::Delete(txn ? txn->txn_id : kInvalidTxnId,
                                       txn ? txn->prev_lsn : kInvalidLsn, rid, before.bytes()),
                     txn, guard.mutable_data(), rid.page_id);
}

Result<uint64_t> TableHeap::CountTuples() const {
  uint64_t n = 0;
  for (auto it = Begin(); it != End(); ++it) {
    SLATE_RETURN_IF_ERROR(it.status());
    ++n;
  }
  return n;
}

Result<uint32_t> TableHeap::CountPages() const {
  uint32_t n = 0;
  page_id_t page_id = first_page_id_;
  while (page_id != kInvalidPageId) {
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(page_id, AccessType::kScan));
    page_id = ConstSlottedPage{guard.data()}.next_page();
    ++n;
  }
  return n;
}

// ---------------------------------------------------------------------------
// TableIterator
// ---------------------------------------------------------------------------
TableIterator TableHeap::Begin(TxnContext* txn) const {
  // Acquire before the first page is touched. A failure is carried into the
  // iterator rather than thrown away: a scan that silently proceeds unlocked
  // after a lock failure is a dirty read wearing a disguise.
  Status lock_status;
  if (txn != nullptr && txn->locks != nullptr) {
    lock_status = txn->locks->LockTableForScan();
  }
  if (!lock_status.ok()) return TableIterator{nullptr, RID{}, lock_status};
  return TableIterator{this, RID{first_page_id_, 0}, Status::Ok()};
}

TableIterator::TableIterator(const TableHeap* heap, RID start, Status lock_status)
    : heap_(heap), rid_(start), status_(std::move(lock_status)) {
  if (!status_.ok()) {
    rid_ = RID{};   // an unlocked scan yields nothing; status() explains why
    return;
  }
  Advance(/*from_current=*/true);
}

TableIterator& TableIterator::operator++() {
  if (!AtEnd()) {
    ++rid_.slot_id;
    Advance(/*from_current=*/true);
  }
  return *this;
}

void TableIterator::Advance(bool from_current) {
  (void)from_current;
  if (heap_ == nullptr) {
    rid_ = RID{};
    return;
  }

  while (rid_.page_id != kInvalidPageId) {
    auto guard = heap_->pool()->FetchPageRead(rid_.page_id, AccessType::kScan);
    if (!guard.ok()) {
      status_ = std::move(guard).status();
      rid_ = RID{};
      return;
    }
    ConstSlottedPage page{guard.value().data()};
    const uint16_t count = page.slot_count();

    for (; rid_.slot_id < count; ++rid_.slot_id) {
      const SlotState state = page.State(rid_.slot_id);

      // Forwarded slots ARE visited: the row's identity is this RID, and
      // following the hop yields the current payload.
      if (state == SlotState::kForwarded) {
        auto target = page.Forward(rid_.slot_id);
        if (!target.ok()) {
          status_ = std::move(target).status();
          rid_ = RID{};
          return;
        }
        auto tguard = heap_->pool()->FetchPageRead(target.value().page_id, AccessType::kLookup);
        if (!tguard.ok()) {
          status_ = std::move(tguard).status();
          rid_ = RID{};
          return;
        }
        ConstSlottedPage tpage{tguard.value().data()};
        auto bytes = tpage.Get(target.value().slot_id);
        if (!bytes.ok()) {
          status_ = std::move(bytes).status();
          rid_ = RID{};
          return;
        }
        tuple_ = Tuple::Copy(bytes.value());
        return;
      }

      if (state != SlotState::kNormal) continue;

      auto bytes = page.Get(rid_.slot_id);
      if (!bytes.ok()) continue;

      // Skip the physical copy of a forwarded row: it is reachable only
      // through its original RID, and returning it here would yield the row a
      // second time in a single scan.
      if ((TupleHeader::Decode(bytes.value()).flags & kFlagForwardTarget) != 0) continue;

      tuple_ = Tuple::Copy(bytes.value());
      return;
    }

    rid_.page_id = page.next_page();
    rid_.slot_id = 0;
  }
  rid_ = RID{};
}

}  // namespace slate
