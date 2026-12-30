#include "table_heap.h"

#include "../../common/macros.h"

#include <cstring>

namespace slate {

Result<TableHeap> TableHeap::Create(BufferPoolManager* pool, LogManager* log, TxnContext* txn) {
  SLATE_ASSIGN_OR_RETURN(auto guard, pool->NewPage(PageType::kHeap));
  const page_id_t first = guard.page_id();
  SlottedPage::Initialize(guard.mutable_data(), first, kInvalidPageId);

  // The slotted layout is applied in memory; AllocatePage only wrote a zeroed
  // page. Without a record for it, recovery restores an addressable page with
  // no layout, and the first insert into the recovered table fails.
  //
  if (log != nullptr && txn != nullptr) {
    LogRecord record = LogRecord::FormatPage(txn->txn_id, txn->prev_lsn, first);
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
      SLATE_RETURN_IF_ERROR(LogAndStamp(
          LogRecord::FormatPage(txn ? txn->txn_id : kInvalidTxnId,
                                txn ? txn->prev_lsn : kInvalidLsn, fresh_id),
          txn, fresh.mutable_data(), fresh_id));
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

// What a slot holds now, as undo will need it: a row, or a forward pointer.
Result<TableHeap::SlotImage> TableHeap::CaptureSlot(ConstSlottedPage page, slot_id_t slot) {
  SlotImage image;
  if (page.State(slot) == SlotState::kForwarded) {
    SLATE_ASSIGN_OR_RETURN(const RID target, page.Forward(slot));
    image.bytes.resize(RID::kEncodedSize);
    target.Encode(image.bytes.data());
    image.is_forward = true;
    return image;
  }
  SLATE_ASSIGN_OR_RETURN(const auto bytes, page.Get(slot));
  image.bytes.assign(bytes.begin(), bytes.end());
  return image;
}

// The three physical steps every update and delete is made of. Each changes one
// slot on one page and logs it with a before image, so undoing them in reverse
// order restores a row however many pages it has moved across.
Status TableHeap::OverwriteSlot(std::span<std::byte> page_bytes, RID rid,
                                std::span<const std::byte> payload, TxnContext* txn) {
  SlottedPage page{page_bytes};
  SLATE_ASSIGN_OR_RETURN(const SlotImage before, CaptureSlot(page, rid.slot_id));
  SLATE_RETURN_IF_ERROR(page.Update(rid.slot_id, payload));
  return LogAndStamp(LogRecord::Update(txn ? txn->txn_id : kInvalidTxnId,
                                       txn ? txn->prev_lsn : kInvalidLsn, rid, before.bytes,
                                       payload),
                     txn, page_bytes, rid.page_id);
}

Status TableHeap::ForwardSlot(RID rid, RID target, TxnContext* txn) {
  SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageWrite(rid.page_id, AccessType::kLookup));
  SlottedPage page{guard.mutable_data()};
  SLATE_ASSIGN_OR_RETURN(const SlotImage before, CaptureSlot(page, rid.slot_id));
  SLATE_RETURN_IF_ERROR(page.SetForward(rid.slot_id, target));

  std::byte encoded[RID::kEncodedSize];
  target.Encode(encoded);
  LogRecord record = LogRecord::Update(txn ? txn->txn_id : kInvalidTxnId,
                                       txn ? txn->prev_lsn : kInvalidLsn, rid, before.bytes,
                                       encoded);
  record.flags |= LogRecord::kAfterIsForward;
  if (before.is_forward) record.flags |= LogRecord::kBeforeIsForward;
  return LogAndStamp(std::move(record), txn, guard.mutable_data(), rid.page_id);
}

Status TableHeap::VacateSlot(RID rid, TxnContext* txn) {
  SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageWrite(rid.page_id, AccessType::kLookup));
  SlottedPage page{guard.mutable_data()};
  SLATE_ASSIGN_OR_RETURN(const SlotImage before, CaptureSlot(page, rid.slot_id));
  SLATE_RETURN_IF_ERROR(page.Delete(rid.slot_id));
  LogRecord record = LogRecord::Delete(txn ? txn->txn_id : kInvalidTxnId,
                                       txn ? txn->prev_lsn : kInvalidLsn, rid, before.bytes);
  if (before.is_forward) record.flags |= LogRecord::kBeforeIsForward;
  return LogAndStamp(std::move(record), txn, guard.mutable_data(), rid.page_id);
}

Status TableHeap::UpdateTuple(RID rid, TupleRef tuple, TxnContext* txn) {
  if (!rid.IsValid()) return Status::InvalidArgument("invalid RID");
  if (tuple.size() > kSlotLengthMask) return Status::OutOfRange("tuple too large for a page");

  SLATE_RETURN_IF_ERROR(LockForWrite(txn, rid));

  // Where the row's bytes are now, when that is not at `rid`.
  RID old_target{};
  {
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageWrite(rid.page_id, AccessType::kLookup));
    ConstSlottedPage page{guard.data()};
    if (rid.slot_id >= page.slot_count()) return Status::NotFound("no such slot");
    const SlotState state = page.State(rid.slot_id);
    if (state == SlotState::kEmpty || state == SlotState::kTombstone) {
      return Status::NotFound("row " + rid.ToString() + " does not exist");
    }
    if (state == SlotState::kForwarded) {
      SLATE_ASSIGN_OR_RETURN(old_target, page.Forward(rid.slot_id));
    } else {
      const Status in_place = OverwriteSlot(guard.mutable_data(), rid, tuple.bytes(), txn);
      if (in_place.code() != StatusCode::kOutOfRange) return in_place;   // done, or a real error
    }
    // The latch ends here. What follows may need this very page, as the target or
    // as the place an insert chooses, and re-entering a held latch deadlocks.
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

  if (old_target.IsValid()) {
    SLATE_ASSIGN_OR_RETURN(auto guard,
                           pool_->FetchPageWrite(old_target.page_id, AccessType::kLookup));
    const Status in_place = OverwriteSlot(guard.mutable_data(), old_target, marked.bytes(), txn);
    if (in_place.code() != StatusCode::kOutOfRange) return in_place;
  }

  // Does not fit where it is. Move it and leave a forward pointer, which is what
  // keeps `rid` -- and every index entry holding it -- valid. Re-pointing `rid`
  // rather than the old copy keeps the chain exactly one hop long.
  SLATE_ASSIGN_OR_RETURN(const RID relocated, InsertTuple(marked, txn));
  SLATE_RETURN_IF_ERROR(ForwardSlot(rid, relocated, txn));
  return old_target.IsValid() ? VacateSlot(old_target, txn) : Status::Ok();
}

Status TableHeap::DeleteTuple(RID rid, TxnContext* txn) {
  if (!rid.IsValid()) return Status::InvalidArgument("invalid RID");
  SLATE_RETURN_IF_ERROR(LockForWrite(txn, rid));

  RID target{};
  {
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(rid.page_id, AccessType::kLookup));
    ConstSlottedPage page{guard.data()};
    if (rid.slot_id >= page.slot_count()) return Status::NotFound("no such slot");
    if (page.State(rid.slot_id) == SlotState::kForwarded) {
      SLATE_ASSIGN_OR_RETURN(target, page.Forward(rid.slot_id));
    }
  }
  SLATE_RETURN_IF_ERROR(VacateSlot(rid, txn));
  return target.IsValid() ? VacateSlot(target, txn) : Status::Ok();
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
  if (heap_ == nullptr || rid_.page_id == kInvalidPageId) {
    rid_ = RID{};
    return;
  }
  if (Status s = CopyPage(rid_.page_id); !s.ok()) {
    Fail(std::move(s));
    return;
  }
  FindRow();
}

TableIterator& TableIterator::operator++() {
  if (!AtEnd()) {
    ++rid_.slot_id;
    FindRow();
  }
  return *this;
}

void TableIterator::Fail(Status status) {
  status_ = std::move(status);
  rid_ = RID{};
}

Status TableIterator::CopyPage(page_id_t page_id) {
  SLATE_ASSIGN_OR_RETURN(auto guard, heap_->pool()->FetchPageRead(page_id, AccessType::kScan));
  if (page_ == nullptr) page_ = std::make_unique_for_overwrite<PageCopy>();
  std::memcpy(page_->data(), guard.data().data(), kPageSize);
  return Status::Ok();
}

Result<bool> TableIterator::ReadForwarded() {
  // Asks the page itself, not the copy: a scan without a table lock (READ
  // UNCOMMITTED) may find the row moved again or deleted since. While this latch
  // is held neither can happen, because both change this slot first.
  SLATE_ASSIGN_OR_RETURN(auto guard,
                         heap_->pool()->FetchPageRead(rid_.page_id, AccessType::kLookup));
  ConstSlottedPage page{guard.data()};
  if (rid_.slot_id >= page.slot_count()) return false;
  const SlotState state = page.State(rid_.slot_id);
  if (state == SlotState::kNormal) {
    SLATE_ASSIGN_OR_RETURN(auto bytes, page.Get(rid_.slot_id));
    // The slot may since have been given to the moved copy of another row.
    if ((TupleHeader::Decode(bytes).flags & kFlagForwardTarget) != 0) return false;
    forwarded_ = Tuple::Copy(bytes);
    return true;
  }
  if (state != SlotState::kForwarded) return false;

  SLATE_ASSIGN_OR_RETURN(const RID target, page.Forward(rid_.slot_id));
  // A row that moved away can later have moved back to the page it left. Latching
  // that a second time would wait for any writer who came in between, who is
  // waiting for the first.
  ReadPageGuard target_guard;
  if (target.page_id != rid_.page_id) {
    SLATE_ASSIGN_OR_RETURN(target_guard,
                           heap_->pool()->FetchPageRead(target.page_id, AccessType::kLookup));
    page = ConstSlottedPage{target_guard.data()};
  }
  SLATE_ASSIGN_OR_RETURN(auto bytes, page.Get(target.slot_id));
  forwarded_ = Tuple::Copy(bytes);
  return true;
}

void TableIterator::FindRow() {
  for (;;) {
    ConstSlottedPage page{*page_};
    const uint16_t count = page.slot_count();

    for (; rid_.slot_id < count; ++rid_.slot_id) {
      const SlotState state = page.State(rid_.slot_id);

      // Forwarded slots ARE visited: the row's identity is this RID, and
      // following the hop yields the current payload.
      if (state == SlotState::kForwarded) {
        auto found = ReadForwarded();
        if (!found.ok()) return Fail(std::move(found).status());
        if (!found.value()) continue;
        tuple_ = forwarded_.ref();
        return;
      }

      if (state != SlotState::kNormal) continue;

      auto bytes = page.Get(rid_.slot_id);
      if (!bytes.ok()) continue;

      // Skip the physical copy of a forwarded row: it is reachable only
      // through its original RID, and returning it here would yield the row a
      // second time in a single scan.
      if ((TupleHeader::Decode(bytes.value()).flags & kFlagForwardTarget) != 0) continue;

      tuple_ = TupleRef{bytes.value()};
      return;
    }

    const page_id_t next = page.next_page();
    if (next == kInvalidPageId) {
      rid_ = RID{};
      return;
    }
    if (Status s = CopyPage(next); !s.ok()) return Fail(std::move(s));
    rid_ = RID{next, 0};
  }
}

}  // namespace slate
