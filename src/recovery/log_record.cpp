#include "log_record.h"

#include "../common/crc32c.h"
#include "../common/macros.h"

#include <cstring>

namespace slate {
namespace {

constexpr size_t kOffSize = 0;
constexpr size_t kOffLsn = 4;
constexpr size_t kOffPrevLsn = 12;
constexpr size_t kOffTxnId = 20;
constexpr size_t kOffType = 28;
constexpr size_t kOffFlags = 30;

// Payload layout for data records, starting at kHeaderSize:
//   0  4  page_id      the page this record MODIFIES
//   4  2  slot_id
//   6  4  index_root
//  30  4  rid_page_id  -- separate from page_id; see the note below
//  10  8  undo_next_lsn   (CLRs only; kInvalidLsn elsewhere)
//  18  4  before_len
//  22  4  after_len
//  26  4  rid_page_id
//  30  .. before bytes, then after bytes
//
// rid_page_id is stored SEPARATELY from page_id and is not a redundancy. For a
// heap record the two coincide. For an index record they do not: page_id names
// the leaf being modified, while the RID points into the heap. Folding them
// into one field silently corrupted the RID of every index record on decode.
constexpr size_t kPayloadFixed = 30;

}  // namespace

const char* LogRecordTypeName(LogRecordType type) noexcept {
  switch (type) {
    case LogRecordType::kInvalid:         return "INVALID";
    case LogRecordType::kBegin:           return "BEGIN";
    case LogRecordType::kCommit:          return "COMMIT";
    case LogRecordType::kAbort:           return "ABORT";
    case LogRecordType::kTxnEnd:          return "TXN-END";
    case LogRecordType::kInsert:          return "INSERT";
    case LogRecordType::kUpdate:          return "UPDATE";
    case LogRecordType::kDelete:          return "DELETE";
    case LogRecordType::kNewPage:         return "NEW-PAGE";
    case LogRecordType::kIndexInsert:     return "INDEX-INSERT";
    case LogRecordType::kIndexDelete:     return "INDEX-DELETE";
    case LogRecordType::kBTreeSmo:        return "BTREE-SMO";
    case LogRecordType::kClr:             return "CLR";
    case LogRecordType::kCheckpointBegin: return "CHECKPOINT-BEGIN";
    case LogRecordType::kCheckpointEnd:   return "CHECKPOINT-END";
  }
  return "UNKNOWN";
}

bool IsValidLogRecordType(uint16_t raw) noexcept {
  switch (static_cast<LogRecordType>(raw)) {
    case LogRecordType::kBegin:
    case LogRecordType::kCommit:
    case LogRecordType::kAbort:
    case LogRecordType::kTxnEnd:
    case LogRecordType::kInsert:
    case LogRecordType::kUpdate:
    case LogRecordType::kDelete:
    case LogRecordType::kNewPage:
    case LogRecordType::kIndexInsert:
    case LogRecordType::kIndexDelete:
    case LogRecordType::kBTreeSmo:
    case LogRecordType::kClr:
    case LogRecordType::kCheckpointBegin:
    case LogRecordType::kCheckpointEnd:
      return true;
    case LogRecordType::kInvalid:
      return false;
  }
  return false;
}

bool IsRedoable(LogRecordType type) noexcept {
  switch (type) {
    case LogRecordType::kInsert:
    case LogRecordType::kUpdate:
    case LogRecordType::kDelete:
    case LogRecordType::kNewPage:
    case LogRecordType::kIndexInsert:
    case LogRecordType::kIndexDelete:
    case LogRecordType::kBTreeSmo:
    case LogRecordType::kClr:
      return true;
    default:
      return false;
  }
}

bool IsUndoable(LogRecordType type) noexcept {
  switch (type) {
    case LogRecordType::kInsert:
    case LogRecordType::kUpdate:
    case LogRecordType::kDelete:
    case LogRecordType::kIndexInsert:
    case LogRecordType::kIndexDelete:
      return true;
    // A CLR is never undone -- that is its whole purpose. An SMO is redo-only.
    default:
      return false;
  }
}

// --- factories -------------------------------------------------------------
namespace {
LogRecord Basic(LogRecordType type, txn_id_t txn, lsn_t prev) {
  LogRecord r;
  r.type = type;
  r.txn_id = txn;
  r.prev_lsn = prev;
  return r;
}
}  // namespace

LogRecord LogRecord::Begin(txn_id_t txn) {
  return Basic(LogRecordType::kBegin, txn, kInvalidLsn);
}
LogRecord LogRecord::Commit(txn_id_t txn, lsn_t prev) {
  return Basic(LogRecordType::kCommit, txn, prev);
}
LogRecord LogRecord::Abort(txn_id_t txn, lsn_t prev) {
  return Basic(LogRecordType::kAbort, txn, prev);
}
LogRecord LogRecord::TxnEnd(txn_id_t txn, lsn_t prev) {
  return Basic(LogRecordType::kTxnEnd, txn, prev);
}

LogRecord LogRecord::Insert(txn_id_t txn, lsn_t prev, RID rid,
                            std::span<const std::byte> after) {
  LogRecord r = Basic(LogRecordType::kInsert, txn, prev);
  r.rid = rid;
  r.after_image.assign(after.begin(), after.end());
  return r;
}

LogRecord LogRecord::Update(txn_id_t txn, lsn_t prev, RID rid,
                            std::span<const std::byte> before,
                            std::span<const std::byte> after) {
  LogRecord r = Basic(LogRecordType::kUpdate, txn, prev);
  r.rid = rid;
  r.before_image.assign(before.begin(), before.end());
  r.after_image.assign(after.begin(), after.end());
  return r;
}

LogRecord LogRecord::Delete(txn_id_t txn, lsn_t prev, RID rid,
                            std::span<const std::byte> before) {
  LogRecord r = Basic(LogRecordType::kDelete, txn, prev);
  r.rid = rid;
  r.before_image.assign(before.begin(), before.end());
  return r;
}

LogRecord LogRecord::IndexInsert(txn_id_t txn, lsn_t prev, page_id_t index, page_id_t leaf,
                                 std::span<const std::byte> key, RID rid) {
  LogRecord r = Basic(LogRecordType::kIndexInsert, txn, prev);
  r.page_id = leaf;
  r.index_root = index;
  r.rid = rid;
  r.after_image.assign(key.begin(), key.end());
  return r;
}

LogRecord LogRecord::IndexDelete(txn_id_t txn, lsn_t prev, page_id_t index, page_id_t leaf,
                                 std::span<const std::byte> key, RID rid) {
  LogRecord r = Basic(LogRecordType::kIndexDelete, txn, prev);
  r.page_id = leaf;
  r.index_root = index;
  r.rid = rid;
  r.before_image.assign(key.begin(), key.end());
  return r;
}

LogRecord LogRecord::BTreeSmo(txn_id_t txn, lsn_t prev) {
  return Basic(LogRecordType::kBTreeSmo, txn, prev);
}

namespace {
constexpr size_t kPageImageStride = sizeof(uint32_t) + kPageSize;
}  // namespace

void LogRecord::AddPageImage(page_id_t page, std::span<const std::byte> image) {
  if (after_image.empty()) page_id = page;
  const size_t at = after_image.size();
  after_image.resize(at + sizeof(uint32_t));
  StoreU32(after_image.data() + at, page);
  after_image.insert(after_image.end(), image.begin(), image.end());
}

size_t LogRecord::PageImageCount() const noexcept {
  // A partial image would mean a malformed record, which redo then rejects.
  return after_image.size() % kPageImageStride == 0 ? after_image.size() / kPageImageStride : 0;
}

page_id_t LogRecord::PageImageId(size_t i) const {
  return LoadU32(after_image.data() + i * kPageImageStride);
}

std::span<const std::byte> LogRecord::PageImage(size_t i) const {
  return std::span{after_image}.subspan(i * kPageImageStride + sizeof(uint32_t), kPageSize);
}

std::vector<page_id_t> LogRecord::RedoPages() const {
  if (!NeedsRedo()) return {};
  if (type != LogRecordType::kBTreeSmo) return {page_id};
  std::vector<page_id_t> pages;
  for (size_t i = 0; i < PageImageCount(); ++i) pages.push_back(PageImageId(i));
  return pages;
}

LogRecord LogRecord::Clr(txn_id_t txn, lsn_t prev, RID rid, lsn_t undo_next,
                         std::span<const std::byte> after) {
  LogRecord r = Basic(LogRecordType::kClr, txn, prev);
  r.rid = rid;
  r.page_id = rid.page_id;
  r.undo_next_lsn = undo_next;
  r.after_image.assign(after.begin(), after.end());
  return r;
}

LogRecord LogRecord::LinkPage(txn_id_t txn, lsn_t prev, page_id_t predecessor,
                              page_id_t successor) {
  LogRecord r = Basic(LogRecordType::kNewPage, txn, prev);
  r.page_id = predecessor;
  r.after_image.resize(sizeof(uint32_t));
  StoreU32(r.after_image.data(), successor);
  return r;
}

LogRecord LogRecord::FormatPage(txn_id_t txn, lsn_t prev, page_id_t page) {
  LogRecord r = LinkPage(txn, prev, page, kInvalidPageId);
  r.flags |= kFormatPage;
  return r;
}

// --- codec -----------------------------------------------------------------
size_t LogRecord::EncodedSize() const {
  return kOverhead + kPayloadFixed + before_image.size() + after_image.size();
}

Status LogRecord::EncodeInto(std::span<std::byte> out) const {
  const size_t total = EncodedSize();
  if (out.size() < total) {
    return Status::InvalidArgument("log record buffer is " + std::to_string(out.size()) +
                                   " bytes, needs " + std::to_string(total));
  }
  if (total > kMaxRecordSize) {
    return Status::OutOfRange("log record of " + std::to_string(total) +
                              " bytes exceeds the maximum");
  }
  std::byte* p = out.data();
  StoreU32(p + kOffSize, static_cast<uint32_t>(total));
  StoreU64(p + kOffLsn, lsn);
  StoreU64(p + kOffPrevLsn, prev_lsn);
  StoreU64(p + kOffTxnId, txn_id);
  StoreU16(p + kOffType, static_cast<uint16_t>(type));
  StoreU16(p + kOffFlags, flags);

  std::byte* pay = p + kHeaderSize;
  StoreU32(pay + 0, page_id != kInvalidPageId ? page_id : rid.page_id);
  StoreU16(pay + 4, rid.slot_id);
  StoreU32(pay + 26, rid.page_id);
  StoreU32(pay + 6, index_root);
  StoreU64(pay + 10, undo_next_lsn);
  StoreU32(pay + 18, static_cast<uint32_t>(before_image.size()));
  StoreU32(pay + 22, static_cast<uint32_t>(after_image.size()));
  std::byte* cursor = pay + kPayloadFixed;
  if (!before_image.empty()) {
    std::memcpy(cursor, before_image.data(), before_image.size());
    cursor += before_image.size();
  }
  if (!after_image.empty()) {
    std::memcpy(cursor, after_image.data(), after_image.size());
  }

  // CRC last, over everything preceding it. A torn tail at the end of the log
  // then fails to decode instead of being replayed as if it were complete.
  StoreU32(p + total - kTrailerSize, Crc32c(0, p, total - kTrailerSize));
  return Status::Ok();
}

Result<uint32_t> LogRecord::PeekSize(std::span<const std::byte> bytes) {
  if (bytes.size() < kHeaderSize) {
    return Status::Corruption("log record header truncated");
  }
  const uint32_t size = LoadU32(bytes.data() + kOffSize);
  if (size < kOverhead + kPayloadFixed || size > kMaxRecordSize) {
    return Status::Corruption("implausible log record size " + std::to_string(size));
  }
  return size;
}

Result<LogRecord> LogRecord::Decode(std::span<const std::byte> bytes) {
  SLATE_ASSIGN_OR_RETURN(const uint32_t size, PeekSize(bytes));
  if (bytes.size() < size) {
    return Status::Corruption("log record claims " + std::to_string(size) +
                              " bytes but only " + std::to_string(bytes.size()) + " are available");
  }
  const std::byte* p = bytes.data();
  const uint32_t stored_crc = LoadU32(p + size - kTrailerSize);
  const uint32_t actual_crc = Crc32c(0, p, size - kTrailerSize);
  if (stored_crc != actual_crc) {
    return Status::Corruption("log record CRC mismatch at offset " +
                              std::to_string(LoadU64(p + kOffLsn)));
  }

  LogRecord r;
  r.lsn = LoadU64(p + kOffLsn);
  r.prev_lsn = LoadU64(p + kOffPrevLsn);
  r.txn_id = LoadU64(p + kOffTxnId);
  const uint16_t raw_type = LoadU16(p + kOffType);
  if (!IsValidLogRecordType(raw_type)) {
    return Status::Corruption("unknown log record type " + std::to_string(raw_type));
  }
  r.type = static_cast<LogRecordType>(raw_type);
  r.flags = LoadU16(p + kOffFlags);

  const std::byte* pay = p + kHeaderSize;
  const page_id_t page = LoadU32(pay + 0);
  r.page_id = page;
  const page_id_t rid_page = LoadU32(pay + 26);
  r.rid = RID{rid_page != kInvalidPageId ? rid_page : page, LoadU16(pay + 4)};
  r.index_root = LoadU32(pay + 6);
  r.undo_next_lsn = LoadU64(pay + 10);
  const uint32_t before_len = LoadU32(pay + 18);
  const uint32_t after_len = LoadU32(pay + 22);

  // Payload lengths come from the file, so they are checked against the record
  // size before being used to size an allocation.
  if (static_cast<uint64_t>(kOverhead) + kPayloadFixed + before_len + after_len != size) {
    return Status::Corruption("log record payload lengths disagree with its size");
  }
  const std::byte* cursor = pay + kPayloadFixed;
  r.before_image.assign(cursor, cursor + before_len);
  cursor += before_len;
  r.after_image.assign(cursor, cursor + after_len);
  return r;
}

std::string LogRecord::ToString() const {
  std::string out = "lsn=" + std::to_string(lsn) + " " + LogRecordTypeName(type) +
                    " txn=" + std::to_string(txn_id);
  if (prev_lsn != kInvalidLsn) out += " prev=" + std::to_string(prev_lsn);
  if (undo_next_lsn != kInvalidLsn) out += " undo_next=" + std::to_string(undo_next_lsn);
  if (rid.IsValid() && IsRedoable(type)) out += " rid=" + rid.ToString();
  if (!before_image.empty()) out += " before=" + std::to_string(before_image.size()) + "B";
  if (!after_image.empty()) out += " after=" + std::to_string(after_image.size()) + "B";
  return out;
}

}  // namespace slate
