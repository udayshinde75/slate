#include "recovery_manager.h"

#include "../common/macros.h"
#include "../storage/page/slotted_page.h"

#include <algorithm>
#include <limits>
#include <cstring>
#include <map>
#include <queue>

namespace slate {

const char* TxnOutcomeName(TxnOutcome outcome) noexcept {
  switch (outcome) {
    case TxnOutcome::kActive:    return "ACTIVE";
    case TxnOutcome::kCommitted: return "COMMITTED";
    case TxnOutcome::kAborted:   return "ABORTED";
  }
  return "UNKNOWN";
}

std::string AnalysisResult::ToString() const {
  std::string out = "analysis: scanned " + std::to_string(records_scanned) + " records, " +
                    std::to_string(txn_table.size()) + " txns in flight, " +
                    std::to_string(dirty_pages.size()) + " dirty pages, " +
                    std::to_string(losers.size()) + " losers, redo from ";
  out += (redo_lsn == kInvalidLsn) ? "(nothing to redo)" : std::to_string(redo_lsn);
  return out;
}

Result<AnalysisResult> RecoveryManager::Analyze(lsn_t begin_checkpoint_lsn) {
  SLATE_CHECK(log_ != nullptr, "analysis needs a log manager");

  const lsn_t start = (begin_checkpoint_lsn == kInvalidLsn) ? kWalHeaderSize
                                                            : begin_checkpoint_lsn;
  SLATE_ASSIGN_OR_RETURN(std::vector<LogRecord> records, log_->ReadFrom(start));

  AnalysisResult result;
  result.records_scanned = records.size();
  result.end_of_log = log_->GetFlushedLsn();

  for (const LogRecord& record : records) {
    result.max_txn_id = std::max(result.max_txn_id, record.txn_id);

    // The catalog's own writes are never rolled back: nobody aborts the
    // existence of a table. Recording them as committed keeps undo away from
    // them, and keeps redo replaying them like any other change.
    if (record.txn_id == kCatalogTxnId) {
      TxnTableEntry& entry = result.txn_table[record.txn_id];
      entry.txn_id = record.txn_id;
      entry.outcome = TxnOutcome::kCommitted;
      for (const page_id_t page : record.RedoPages()) {
        result.dirty_pages.try_emplace(page, record.lsn);
      }
      continue;
    }

    // A record written outside any transaction has no transaction to roll back.
    // Entering it in the table would invent one, "txn 0", that never commits and
    // is therefore always a loser. Index maintenance logs this way, so undo used
    // to be handed an INDEX-INSERT it cannot reverse and recovery failed. Redo
    // still applies these: only the dirty page table below concerns them.
    const bool transactional = record.txn_id != kInvalidTxnId;

    // --- transaction table -------------------------------------------------
    if (transactional) switch (record.type) {
      case LogRecordType::kTxnEnd:
        // The transaction is fully resolved -- committed or rolled back and
        // logged as such. Recovery owes it nothing.
        result.txn_table.erase(record.txn_id);
        break;

      case LogRecordType::kCommit: {
        TxnTableEntry& entry = result.txn_table[record.txn_id];
        entry.txn_id = record.txn_id;
        entry.last_lsn = record.lsn;
        entry.outcome = TxnOutcome::kCommitted;
        break;
      }

      case LogRecordType::kAbort: {
        TxnTableEntry& entry = result.txn_table[record.txn_id];
        entry.txn_id = record.txn_id;
        entry.last_lsn = record.lsn;
        entry.outcome = TxnOutcome::kAborted;
        break;
      }

      case LogRecordType::kCheckpointBegin:
      case LogRecordType::kCheckpointEnd:
        break;  // no effect on the tables; phase 7c reads the end record's snapshot

      default: {
        // BEGIN and every data record advance the chain head. A transaction
        // that already committed cannot be demoted by a later record -- that
        // would mean a record after its COMMIT, which is malformed.
        TxnTableEntry& entry = result.txn_table[record.txn_id];
        if (entry.txn_id == kInvalidTxnId) entry.txn_id = record.txn_id;
        if (entry.outcome == TxnOutcome::kActive) entry.last_lsn = record.lsn;
        break;
      }
    }

    // --- dirty page table --------------------------------------------------
    // Only the FIRST record to dirty a page sets its recLSN. Later ones do not
    // move it earlier, and must not move it later: recLSN has to stay the
    // earliest change that might still be missing from disk, or redo would skip
    // work it needs to do.
    for (const page_id_t page : record.RedoPages()) {
      result.dirty_pages.try_emplace(page, record.lsn);
    }
  }

  // --- redo start point ----------------------------------------------------
  if (!result.dirty_pages.empty()) {
    lsn_t earliest = std::numeric_limits<lsn_t>::max();
    for (const auto& [page_id, rec_lsn] : result.dirty_pages) {
      earliest = std::min(earliest, rec_lsn);
    }
    result.redo_lsn = earliest;
  }

  // --- losers --------------------------------------------------------------
  // Anything not committed must be undone. An explicitly ABORTED transaction is
  // still a loser: the abort was logged, but there is no guarantee the undo had
  // finished when the crash hit.
  for (const auto& [txn_id, entry] : result.txn_table) {
    if (entry.outcome != TxnOutcome::kCommitted) result.losers.push_back(txn_id);
  }
  std::sort(result.losers.begin(), result.losers.end());

  return result;
}

std::string RedoStats::ToString() const {
  return "redo: examined " + std::to_string(records_examined) + ", applied " +
         std::to_string(records_applied) + ", skipped (clean=" +
         std::to_string(skipped_not_dirty) + " recLSN=" + std::to_string(skipped_rec_lsn) +
         " pageLSN=" + std::to_string(skipped_page_lsn) + " missing=" +
         std::to_string(skipped_missing_page) + ")";
}

namespace {
// Makes a slot hold what a log record says it held: a row, a forward pointer, or
// -- when there is no image -- nothing. The last is what the CLR for an undone
// INSERT carries; placing its empty image as a row would leave a live row of zero
// bytes, which the next scan cannot decode.
Status PlaceSlotImage(SlottedPage& page, slot_id_t slot, std::span<const std::byte> image,
                      bool is_forward) {
  if (image.empty()) return page.RedoDeleteAt(slot);
  return is_forward ? page.RedoForwardAt(slot, image) : page.RedoPlaceAt(slot, image);
}
}  // namespace

Result<LogRecord> UndoHeapRecord(const LogRecord& record, lsn_t prev_lsn,
                                 std::span<std::byte> page_bytes) {
  if (record.type != LogRecordType::kInsert && record.type != LogRecordType::kUpdate &&
      record.type != LogRecordType::kDelete) {
    return Status::Internal("undoable record with no undo handler: " +
                            std::string{LogRecordTypeName(record.type)});
  }
  // An INSERT has no before image, which is exactly right: nothing was there. The
  // CLR carries whatever the slot now holds, so redoing it repeats this step.
  const bool forward = (record.flags & LogRecord::kBeforeIsForward) != 0;
  SlottedPage page{page_bytes};
  SLATE_RETURN_IF_ERROR(PlaceSlotImage(page, record.rid.slot_id, record.before_image, forward));
  LogRecord clr = LogRecord::Clr(record.txn_id, prev_lsn, record.rid, record.prev_lsn,
                                 record.before_image);
  if (forward) clr.flags |= LogRecord::kAfterIsForward;
  return clr;
}

Result<RedoStats> RecoveryManager::Redo(const AnalysisResult& analysis) {
  SLATE_CHECK(log_ != nullptr && pool_ != nullptr, "redo needs a log and a buffer pool");

  RedoStats stats;
  if (analysis.redo_lsn == kInvalidLsn) return stats;  // nothing was dirty

  SLATE_ASSIGN_OR_RETURN(std::vector<LogRecord> records, log_->ReadFrom(analysis.redo_lsn));

  for (const LogRecord& record : records) {
    if (!record.NeedsRedo()) continue;
    // One record can cover several pages. Each is judged on its own LSN: some may
    // have reached disk before the crash and others not.
    const std::vector<page_id_t> pages = record.RedoPages();
    if (pages.empty()) {
      return Status::Corruption("BTREE-SMO record does not carry whole page images");
    }
    for (size_t page_index = 0; page_index < pages.size(); ++page_index) {
      const page_id_t page_id = pages[page_index];
      ++stats.records_examined;

      // Filter 1: the page was not dirty at the crash, so every change to it had
      // already reached disk.
      auto dirty = analysis.dirty_pages.find(page_id);
      if (dirty == analysis.dirty_pages.end()) {
        ++stats.skipped_not_dirty;
        continue;
      }
      // Filter 2: this change predates the first change that was still missing,
      // so it is already on disk.
      if (dirty->second > record.lsn) {
        ++stats.skipped_rec_lsn;
        continue;
      }

      // Repeat history for allocation before repeating it for content: a page
      // the log names must be addressable, even though the crash reverted the
      // in-memory high-water mark that made it so.
      if (disk_ != nullptr) {
        SLATE_RETURN_IF_ERROR(disk_->EnsurePageCount(page_id));
      }

      auto guard = pool_->FetchPageWrite(page_id, AccessType::kLookup);
      if (!guard.ok()) {
        // A page named by the log may legitimately be gone -- freed, or never
        // created because the crash beat the allocation. Redo of a change to a
        // page that does not exist is a no-op, not a failure.
        if (guard.status().code() == StatusCode::kOutOfRange ||
            guard.status().code() == StatusCode::kNotFound) {
          ++stats.skipped_missing_page;
          continue;
        }
        return std::move(guard).status();
      }
      auto bytes = guard.value().mutable_data();

      // Filter 3: THE idempotence check. The page records the LSN of the last
      // change applied to it, so if that is already at or past this record, the
      // change is present and must not be applied again.
      //
      // This single comparison is why redo is idempotent, and therefore why
      // crashing *during* recovery is survivable: recovery simply runs again and
      // skips everything it already did.
      const PageHeader header = PageHeader::Decode(bytes);
      if (header.lsn >= record.lsn) {
        ++stats.skipped_page_lsn;
        continue;
      }

      // A page recovered by raising the high-water mark is a generic zeroed page,
      // not a slotted one: its free pointer is 0 rather than page-size, so it has
      // no free region at all. Give it a heap layout before applying row changes.
      // Safe precisely because filter 3 has already established that this page
      // predates the record, so there is nothing on it to destroy.
      if (record.type == LogRecordType::kInsert || record.type == LogRecordType::kUpdate ||
          record.type == LogRecordType::kDelete || record.type == LogRecordType::kClr ||
          record.type == LogRecordType::kNewPage) {
        // page_type alone is not enough: DiskManager::AllocatePage stamps kHeap
        // while zeroing the body, so a page can claim to be a heap page yet have
        // free_ptr == 0 and therefore no free region at all. The slotted layout
        // is applied in memory by TableHeap, and a crash loses exactly that.
        const bool wrong_type = PageHeader::Decode(bytes).page_type != PageType::kHeap;
        const bool unformatted = ConstSlottedPage{bytes}.free_ptr() == 0;
        const bool reused = record.type == LogRecordType::kNewPage &&
                            (record.flags & LogRecord::kFormatPage) != 0;
        if (wrong_type || unformatted || reused) {
          SlottedPage::Initialize(bytes, record.page_id);
        }
      }

      Status applied;
      switch (record.type) {
        case LogRecordType::kInsert:
        case LogRecordType::kUpdate:
        case LogRecordType::kClr: {
          SlottedPage page{bytes};
          applied = PlaceSlotImage(page, record.rid.slot_id, record.after_image,
                                   (record.flags & LogRecord::kAfterIsForward) != 0);
          break;
        }
        case LogRecordType::kDelete: {
          SlottedPage page{bytes};
          applied = page.RedoDeleteAt(record.rid.slot_id);
          break;
        }
        case LogRecordType::kNewPage: {
          // Re-establish the chain link. Emphatically NOT re-initialising the
          // page: an earlier version of this handler called Initialize(), which
          // ZEROES it -- destroying live rows on any page that had survived.
          if (record.after_image.size() != sizeof(uint32_t)) {
            applied = Status::Corruption("kNewPage record has no successor page id");
            break;
          }
          SlottedPage page{bytes};
          page.set_next_page(LoadU32(record.after_image.data()));
          applied = Status::Ok();
          break;
        }
        case LogRecordType::kBTreeSmo: {
          // Redo-only, and applied as a whole-page image. A split rearranges an
          // unbounded number of entries across pages, so replaying it logically
          // would mean re-running the split algorithm at recovery time; copying
          // the after-image does not.
          const auto image = record.PageImage(page_index);
          std::memcpy(bytes.data(), image.data(), kPageSize);
          applied = Status::Ok();
          break;
        }
        case LogRecordType::kIndexInsert:
        case LogRecordType::kIndexDelete:
          // Applied through an injected handler, not directly.
          //
          // Recovery is layer 2 and the B+ tree is layer 3, so calling the tree's
          // page views from here would invert the layering -- and the linker says
          // so: slate_recovery would need slate_index, which needs slate_recovery.
          // The index registers a handler instead; when none is registered these
          // records are counted rather than silently dropped.
          if (index_redo_ != nullptr) {
            applied = index_redo_(record, bytes);
          } else {
            ++stats.skipped_missing_page;
            continue;
          }
          break;
        default:
          applied = Status::Internal("redoable record type with no redo handler: " +
                                     std::string{LogRecordTypeName(record.type)});
          break;
      }
      SLATE_RETURN_IF_ERROR(applied);

      // Stamp the page with the LSN it now reflects. Without this the page would
      // be replayed again on the next recovery, and filter 3 would never fire.
      PageHeader updated = PageHeader::Decode(bytes);
      updated.lsn = record.lsn;
      updated.Encode(bytes);
      SealPage(bytes, page_id);
      ++stats.records_applied;
    }
  }
  return stats;
}

std::string UndoStats::ToString() const {
  return "undo: " + std::to_string(records_undone) + " records undone, " +
         std::to_string(clrs_written) + " CLRs written, " + std::to_string(clrs_skipped) +
         " already compensated, " + std::to_string(transactions_ended) + " transactions ended";
}

Result<UndoStats> RecoveryManager::Undo(const AnalysisResult& analysis) {
  SLATE_CHECK(log_ != nullptr && pool_ != nullptr, "undo needs a log and a buffer pool");

  UndoStats stats;
  if (analysis.losers.empty()) return stats;

  // Undo needs random access by LSN to walk the prev_lsn chains, so the whole
  // log is indexed. Bounded by log size, which checkpointing keeps bounded.
  SLATE_ASSIGN_OR_RETURN(std::vector<LogRecord> all, log_->ReadFrom(kWalHeaderSize));
  std::map<lsn_t, const LogRecord*> by_lsn;
  for (const LogRecord& record : all) by_lsn.emplace(record.lsn, &record);

  // Max-heap over the chain heads. Taking the globally highest LSN each time is
  // what turns many interleaved rollbacks into one backward pass.
  std::priority_queue<lsn_t> pending;
  std::map<txn_id_t, lsn_t> chain_head;  // txn -> most recent record it wrote
  for (const txn_id_t loser : analysis.losers) {
    auto entry = analysis.txn_table.find(loser);
    if (entry == analysis.txn_table.end()) continue;
    if (entry->second.last_lsn == kInvalidLsn) continue;
    pending.push(entry->second.last_lsn);
    chain_head[loser] = entry->second.last_lsn;
  }

  while (!pending.empty()) {
    const lsn_t lsn = pending.top();
    pending.pop();
    if (lsn == kInvalidLsn) continue;

    auto found = by_lsn.find(lsn);
    if (found == by_lsn.end()) continue;  // predates the retained log
    const LogRecord& record = *found->second;

    // A CLR is never undone. Meeting one means a previous rollback attempt
    // already compensated this step, so jump straight to where it left off.
    if (record.type == LogRecordType::kClr) {
      ++stats.clrs_skipped;
      if (record.undo_next_lsn != kInvalidLsn) {
        pending.push(record.undo_next_lsn);
      } else {
        LogRecord end = LogRecord::TxnEnd(record.txn_id, record.lsn);
        SLATE_RETURN_IF_ERROR(log_->Append(end).status());
        ++stats.transactions_ended;
      }
      continue;
    }

    if (!IsUndoable(record.type)) {
      // Anything redo-only, and the BEGIN that 1.1 and earlier wrote for every
      // transaction. Nothing to reverse; keep walking.
      if (record.prev_lsn != kInvalidLsn) {
        pending.push(record.prev_lsn);
      } else {
        LogRecord end = LogRecord::TxnEnd(record.txn_id, record.lsn);
        SLATE_RETURN_IF_ERROR(log_->Append(end).status());
        ++stats.transactions_ended;
      }
      continue;
    }

    // Index changes are reversed through the tree, which latches and logs its own
    // pages, so they take none of the heap path below. The CLR names no page: it
    // only records that this step is done. A crash between the two repeats the
    // step, which is harmless -- see Engine::UndoIndexRecord.
    if (index_undo_ != nullptr && (record.type == LogRecordType::kIndexInsert ||
                                   record.type == LogRecordType::kIndexDelete)) {
      SLATE_RETURN_IF_ERROR(index_undo_(record));
      ++stats.records_undone;
      LogRecord clr = LogRecord::Clr(record.txn_id, chain_head[record.txn_id], RID{},
                                     record.prev_lsn, {});
      SLATE_ASSIGN_OR_RETURN(chain_head[record.txn_id], log_->Append(clr));
      ++stats.clrs_written;
      if (record.prev_lsn != kInvalidLsn) {
        pending.push(record.prev_lsn);
      } else {
        LogRecord end = LogRecord::TxnEnd(record.txn_id, chain_head[record.txn_id]);
        SLATE_RETURN_IF_ERROR(log_->Append(end).status());
        ++stats.transactions_ended;
      }
      continue;
    }

    auto guard = pool_->FetchPageWrite(record.rid.page_id, AccessType::kLookup);
    if (!guard.ok()) {
      if (guard.status().code() == StatusCode::kOutOfRange ||
          guard.status().code() == StatusCode::kNotFound) {
        if (record.prev_lsn != kInvalidLsn) pending.push(record.prev_lsn);
        continue;
      }
      return std::move(guard).status();
    }
    auto bytes = guard.value().mutable_data();
    SLATE_ASSIGN_OR_RETURN(LogRecord clr,
                           UndoHeapRecord(record, chain_head[record.txn_id], bytes));
    ++stats.records_undone;

    // Log the compensation BEFORE releasing the page, and stamp its LSN, so a
    // crash here leaves the page and the log agreeing.
    SLATE_ASSIGN_OR_RETURN(const lsn_t clr_lsn, log_->Append(clr));
    chain_head[record.txn_id] = clr_lsn;
    ++stats.clrs_written;

    PageHeader header = PageHeader::Decode(bytes);
    header.lsn = clr_lsn;
    header.Encode(bytes);
    SealPage(bytes, record.rid.page_id);

    if (record.prev_lsn != kInvalidLsn) {
      pending.push(record.prev_lsn);
    } else {
      LogRecord end = LogRecord::TxnEnd(record.txn_id, clr_lsn);
      SLATE_RETURN_IF_ERROR(log_->Append(end).status());
      ++stats.transactions_ended;
    }
  }

  SLATE_RETURN_IF_ERROR(log_->FlushAll());
  return stats;
}

Status RecoveryManager::Recover() {
  SLATE_ASSIGN_OR_RETURN(const AnalysisResult analysis, Analyze());
  SLATE_RETURN_IF_ERROR(Redo(analysis).status());
  SLATE_RETURN_IF_ERROR(Undo(analysis).status());
  return pool_->FlushAll();
}

}  // namespace slate
