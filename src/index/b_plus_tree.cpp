#include "b_plus_tree.h"

#include "../common/macros.h"

#include <algorithm>
#include <utility>

namespace slate {
namespace {

// Where to split a full leaf.
//
// The midpoint is right for random inserts. For monotonically increasing keys
// -- auto-increment primary keys, i.e. the single most common real workload --
// midpoint splitting leaves every node permanently half full, wasting half the
// index. When the new key lands at the very end of the rightmost leaf, split
// 90/10 instead so the left half stays nearly packed. PostgreSQL and InnoDB
// both do this; it is ~10 lines and roughly doubles density on the most common
// schema in existence.
size_t ChooseLeafSplit(size_t entry_count, bool appending_at_end, bool is_rightmost,
                       bool heuristic_enabled) {
  if (heuristic_enabled && appending_at_end && is_rightmost) {
    const size_t at = entry_count * 9 / 10;
    return std::max<size_t>(1, std::min(at, entry_count - 1));
  }
  return entry_count / 2;
}

// Split a run of entries so both halves fit, honouring `preferred` when it can.
// Necessary because entries are variable length: a byte-blind count split can
// leave one half over capacity.
template <typename Entry, typename SizeOf>
size_t FeasibleSplit(const std::vector<Entry>& entries, size_t preferred, SizeOf size_of) {
  const size_t n = entries.size();
  SLATE_CHECK(n >= 2, "cannot split fewer than two entries");
  std::vector<size_t> prefix(n + 1, 0);
  for (size_t i = 0; i < n; ++i) prefix[i + 1] = prefix[i] + size_of(entries[i]);
  const size_t total = prefix[n];

  const auto fits = [&](size_t at) {
    return prefix[at] <= kNodeUsableBytes && (total - prefix[at]) <= kNodeUsableBytes;
  };
  preferred = std::clamp<size_t>(preferred, 1, n - 1);
  if (fits(preferred)) return preferred;

  // Walk outward from the preferred point to the nearest feasible split.
  for (size_t delta = 1; delta < n; ++delta) {
    if (preferred >= delta + 1 && fits(preferred - delta)) return preferred - delta;
    if (preferred + delta <= n - 1 && fits(preferred + delta)) return preferred + delta;
  }
  return preferred;  // caller reports the resulting OutOfRange
}

size_t LeafEntrySize(const LeafEntry& e) { return e.key.size() + kLeafSlotSize; }
size_t InternalEntrySize(const InternalEntry& e) { return e.key.size() + kInternalSlotSize; }

}  // namespace

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------
// The page is mutated in memory BEFORE the record is appended, which looks like
// a write-ahead violation and is not: the rule governs when a page may reach
// DISK, not when it may change in memory. The buffer pool refuses to write any
// page whose LSN exceeds the flushed LSN, so the log always lands first.
Status BPlusTree::RedoIndexRecord(const LogRecord& record, std::span<std::byte> page_bytes) {
  // A leaf reached by raising the high-water mark is a zeroed page with no leaf
  // layout at all.
  if (PageHeader::Decode(page_bytes).page_type != PageType::kBTreeLeaf) {
    LeafPage::Initialize(page_bytes, record.page_id);
  }
  LeafPage leaf{page_bytes};

  if (record.type == LogRecordType::kIndexInsert) {
    // Idempotent: an entry already present is not an error. The page-LSN check
    // proves only that the PAGE predates this record, and a page image restored
    // by an SMO may already contain the entry.
    if (leaf.Find(record.after_image) != leaf.key_count()) return Status::Ok();
    return leaf.Insert(record.after_image, record.rid);
  }
  const uint16_t index = leaf.Find(record.before_image);
  return index == leaf.key_count() ? Status::Ok() : leaf.RemoveAt(index);
}

Status BPlusTree::LogAndStamp(LogRecord record, std::span<std::byte> page_bytes,
                              page_id_t page_id) {
  if (log_ == nullptr) return Status::Ok();
  SLATE_ASSIGN_OR_RETURN(const lsn_t lsn, log_->Append(record));
  if (txn_ != nullptr) txn_->prev_lsn = lsn;

  PageHeader header = PageHeader::Decode(page_bytes);
  header.lsn = lsn;
  header.Encode(page_bytes);
  SealPage(page_bytes, page_id);
  return Status::Ok();
}

Status BPlusTree::LogSmo(std::span<std::byte> page_bytes, page_id_t page_id) {
  if (log_ == nullptr) return Status::Ok();
  // The whole page travels in the record. A split rearranges an unbounded
  // number of entries across two pages, so a logical description would have to
  // reproduce the split algorithm at recovery time; a page image does not.
  return LogAndStamp(LogRecord::BTreeSmo(txn_ != nullptr ? txn_->txn_id : kInvalidTxnId,
                                         txn_ != nullptr ? txn_->prev_lsn : kInvalidLsn,
                                         page_id, page_bytes),
                     page_bytes, page_id);
}

Result<BPlusTree> BPlusTree::Create(BufferPoolManager* pool, KeySchema key_schema,
                                    LogManager* log) {
  SLATE_CHECK(pool != nullptr, "b+tree needs a buffer pool");
  SLATE_ASSIGN_OR_RETURN(auto guard, pool->NewPage(PageType::kBTreeLeaf));
  const page_id_t root = guard.page_id();
  LeafPage::Initialize(guard.mutable_data(), root);
  BPlusTree tree{pool, root, std::move(key_schema)};
  tree.set_log(log);
  SLATE_RETURN_IF_ERROR(tree.LogSmo(guard.mutable_data(), root));
  return tree;
}

BPlusTree BPlusTree::Open(BufferPoolManager* pool, page_id_t root, KeySchema key_schema) {
  return BPlusTree{pool, root, std::move(key_schema)};
}

// ---------------------------------------------------------------------------
// Descent
// ---------------------------------------------------------------------------
// Does this leaf still own `key`?
//
// The descent releases each level's read latch as it goes, so between choosing
// a leaf and write-latching it the leaf may have split -- and the half we hold
// may no longer be the half the key belongs to. A leaf owns a key when the key
// is below its high key (the first key of its right sibling), which the split
// maintains precisely so this question can be answered locally.
bool BPlusTree::LeafCoversKey(std::span<const std::byte> page,
                              std::span<const std::byte> key) const {
  const LeafView leaf{page};
  if (leaf.next_page() == kInvalidPageId) return true;   // rightmost: owns everything above
  if (leaf.key_count() == 0) return true;
  // Below the last key we hold, so no split could have moved this key right.
  return CompareKeys(key, leaf.KeyAt(leaf.key_count() - 1)) <= 0;
}

Status BPlusTree::DescendToLeaf(std::span<const std::byte> key, std::vector<PathEntry>* path,
                                page_id_t* leaf_out) const {
  page_id_t current = root_page_id_.load(std::memory_order_relaxed);
  for (int depth = 0; depth < 64; ++depth) {
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(current, AccessType::kLookup));
    const NodeView node{guard.data()};
    if (node.is_leaf()) {
      *leaf_out = current;
      return Status::Ok();
    }
    const InternalView internal{guard.data()};
    if (internal.child_count() == 0) {
      return Status::Corruption("internal node " + std::to_string(current) + " has no children");
    }
    const uint16_t child_index = internal.FindChildIndex(key);
    if (path != nullptr) path->push_back(PathEntry{current, child_index});
    current = internal.ChildAt(child_index);
  }
  return Status::Corruption("b+tree descent exceeded 64 levels; the tree has a cycle");
}

Result<page_id_t> BPlusTree::LeftmostLeaf() const {
  page_id_t current = root_page_id_.load(std::memory_order_relaxed);
  for (int depth = 0; depth < 64; ++depth) {
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(current, AccessType::kLookup));
    const NodeView node{guard.data()};
    if (node.is_leaf()) return current;
    const InternalView internal{guard.data()};
    if (internal.child_count() == 0) return Status::Corruption("internal node has no children");
    current = internal.ChildAt(0);
  }
  return Status::Corruption("b+tree descent exceeded 64 levels");
}

// ---------------------------------------------------------------------------
// Lookup
// ---------------------------------------------------------------------------
Result<RID> BPlusTree::Lookup(std::span<const std::byte> key) const {
  page_id_t leaf_id = kInvalidPageId;
  SLATE_RETURN_IF_ERROR(DescendToLeaf(key, nullptr, &leaf_id));
  SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(leaf_id, AccessType::kLookup));
  const LeafView leaf{guard.data()};
  const uint16_t index = leaf.Find(key);
  if (index == leaf.key_count()) return Status::NotFound("key not present in index");
  return leaf.RidAt(index);
}

// ---------------------------------------------------------------------------
// Insert
// ---------------------------------------------------------------------------
Status BPlusTree::Insert(std::span<const std::byte> key, RID rid) {
  if (key.size() + kLeafSlotSize > kNodeUsableBytes / 2) {
    // A key must be small enough that two fit in a node, or the tree cannot
    // maintain its branching invariant.
    return Status::OutOfRange("index key of " + std::to_string(key.size()) +
                              " bytes is too large for a " + std::to_string(kPageSize) +
                              " byte page");
  }

  // --- optimistic attempt -------------------------------------------------
  //
  // No structure latch. The descent read-latches each level and the leaf gets a
  // write latch, which is enough as long as the leaf does not split: the write
  // latch is held continuously from the moment the leaf is selected until the
  // mutation lands, so nothing can move the key range out from under it.
  //
  // The subtle part is that DescendToLeaf releases each level's read latch as it
  // moves on, so the leaf it names may have split by the time we latch it. That
  // is caught below by re-checking the leaf's key range rather than trusting the
  // descent's answer.
  {
    page_id_t leaf_id = kInvalidPageId;
    SLATE_RETURN_IF_ERROR(DescendToLeaf(key, nullptr, &leaf_id));

    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageWrite(leaf_id, AccessType::kLookup));
    const NodeView node{guard.data()};
    if (node.is_leaf() && LeafCoversKey(guard.data(), key)) {
      LeafPage leaf{guard.mutable_data()};
      if (leaf.Find(key) != leaf.key_count()) {
        return Status{StatusCode::kConstraintViolation, "duplicate key in unique index"};
      }
      const Status inserted = leaf.Insert(key, rid);
      if (inserted.ok()) {
        return LogAndStamp(LogRecord::IndexInsert(txn_ != nullptr ? txn_->txn_id : kInvalidTxnId,
                                                  txn_ != nullptr ? txn_->prev_lsn : kInvalidLsn,
                                                  index_oid_, leaf_id, key, rid),
                           guard.mutable_data(), leaf_id);
      }
      if (inserted.code() != StatusCode::kOutOfRange) return inserted;
    }
    // Falls through on: leaf full (needs a split), or the leaf no longer covers
    // this key (it split under us). Both need the structure latch.
  }

  // --- pessimistic retry --------------------------------------------------
  //
  // Everything above is released before this is taken. Re-descend under it,
  // because the tree may have changed while the optimistic attempt ran.
  std::lock_guard structure_lock(*structure_latch_);

  std::vector<PathEntry> path;
  page_id_t leaf_id = kInvalidPageId;
  SLATE_RETURN_IF_ERROR(DescendToLeaf(key, &path, &leaf_id));

  {
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageWrite(leaf_id, AccessType::kLookup));
    LeafPage leaf{guard.mutable_data()};
    if (leaf.Find(key) != leaf.key_count()) {
      return Status{StatusCode::kConstraintViolation, "duplicate key in unique index"};
    }
    // It may fit now: another writer's split could have made room.
    const Status inserted = leaf.Insert(key, rid);
    if (inserted.ok()) {
      return LogAndStamp(LogRecord::IndexInsert(txn_ != nullptr ? txn_->txn_id : kInvalidTxnId,
                                                txn_ != nullptr ? txn_->prev_lsn : kInvalidLsn,
                                                index_oid_, leaf_id, key, rid),
                         guard.mutable_data(), leaf_id);
    }
    if (inserted.code() != StatusCode::kOutOfRange) return inserted;
  }
  return SplitLeafAndInsert(leaf_id, key, rid, &path);
}

Status BPlusTree::SplitLeafAndInsert(page_id_t leaf_id, std::span<const std::byte> key, RID rid,
                                     std::vector<PathEntry>* path) {
  std::vector<LeafEntry> entries;
  page_id_t old_next = kInvalidPageId;
  bool is_rightmost = false;
  {
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(leaf_id, AccessType::kLookup));
    const LeafView leaf{guard.data()};
    entries = leaf.ExtractAll();
    old_next = leaf.next_page();
    is_rightmost = old_next == kInvalidPageId;
  }

  // Place the new entry in sorted position, then decide where to cut.
  const auto at = std::lower_bound(entries.begin(), entries.end(), key,
                                   [](const LeafEntry& e, std::span<const std::byte> k) {
                                     return CompareKeys(e.key, k) < 0;
                                   });
  const bool appending_at_end = at == entries.end();
  entries.insert(at, LeafEntry{EncodedKey(key.begin(), key.end()), rid});

  const size_t preferred =
      ChooseLeafSplit(entries.size(), appending_at_end, is_rightmost, rightmost_split_);
  const size_t split = FeasibleSplit(entries, preferred, LeafEntrySize);

  const std::vector<LeafEntry> left(entries.begin(),
                                    entries.begin() + static_cast<ptrdiff_t>(split));
  const std::vector<LeafEntry> right(entries.begin() + static_cast<ptrdiff_t>(split),
                                     entries.end());
  SLATE_CHECK(!left.empty() && !right.empty(), "leaf split produced an empty half");

  // The images below carry the new key, which is enough for redo. But they are
  // redo-only, so without this record undo would never learn that the key was
  // inserted, and a rollback would leave it behind. Logged BEFORE the images: a
  // crash in between undoes an insert that never happened, which is a no-op.
  if (log_ != nullptr && txn_ != nullptr) {
    LogRecord inserted = LogRecord::IndexInsert(txn_->txn_id, txn_->prev_lsn, index_oid_,
                                                leaf_id, key, rid);
    inserted.flags |= LogRecord::kUndoOnly;
    SLATE_ASSIGN_OR_RETURN(txn_->prev_lsn, log_->Append(inserted));
  }

  SLATE_ASSIGN_OR_RETURN(auto new_guard, pool_->NewPage(PageType::kBTreeLeaf));
  const page_id_t new_leaf_id = new_guard.page_id();
  LeafPage::Initialize(new_guard.mutable_data(), new_leaf_id);

  // Each page touched by the split gets its own redo-only record carrying its
  // full after-image. A split is not atomic across pages, so recovery must be
  // able to reconstruct every one of them independently and in any order.
  {
    LeafPage new_leaf{new_guard.mutable_data()};
    SLATE_RETURN_IF_ERROR(new_leaf.LoadAll(right));
    new_leaf.set_next_page(old_next);
    new_leaf.set_prev_page(leaf_id);
    SLATE_RETURN_IF_ERROR(LogSmo(new_guard.mutable_data(), new_leaf_id));
  }
  {
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageWrite(leaf_id, AccessType::kLookup));
    LeafPage leaf{guard.mutable_data()};
    SLATE_RETURN_IF_ERROR(leaf.LoadAll(left));
    leaf.set_next_page(new_leaf_id);
    SLATE_RETURN_IF_ERROR(LogSmo(guard.mutable_data(), leaf_id));
  }
  if (old_next != kInvalidPageId) {
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageWrite(old_next, AccessType::kLookup));
    LeafPage{guard.mutable_data()}.set_prev_page(new_leaf_id);
    // The successor's back-pointer changed too. Omitting this leaves a chain
    // that reads correctly forward and is broken backward after a crash.
    SLATE_RETURN_IF_ERROR(LogSmo(guard.mutable_data(), old_next));
  }

  // A LEAF SPLIT COPIES THE SEPARATOR UP: the key remains in the right leaf,
  // because leaves hold all the data. Contrast InsertIntoParent, where an
  // internal split PUSHES its middle key up and removes it from both halves.
  // Getting these two backwards is the classic B+ tree bug -- the tree looks
  // correct for hundreds of inserts and then loses a key.
  const EncodedKey separator = right.front().key;
  new_guard.Drop();
  return InsertIntoParent(path, separator, new_leaf_id);
}

Status BPlusTree::InsertIntoParent(std::vector<PathEntry>* path, const EncodedKey& separator,
                                  page_id_t right_child) {
  EncodedKey up_key = separator;
  page_id_t new_right = right_child;

  while (!path->empty()) {
    const PathEntry parent = path->back();
    path->pop_back();

    {
      SLATE_ASSIGN_OR_RETURN(auto guard,
                             pool_->FetchPageWrite(parent.page_id, AccessType::kLookup));
      InternalPage node{guard.mutable_data()};
      const Status inserted = node.InsertChild(up_key, new_right);
      if (inserted.ok()) {
        // The parent gained a child pointer. Without this record a crash leaves
        // the split's new sibling on disk with nothing referencing it.
        return LogSmo(guard.mutable_data(), parent.page_id);
      }
      if (inserted.code() != StatusCode::kOutOfRange) return inserted;
    }

    // Full: split this internal node.
    std::vector<InternalEntry> entries;
    uint16_t level = 0;
    {
      SLATE_ASSIGN_OR_RETURN(auto guard,
                             pool_->FetchPageRead(parent.page_id, AccessType::kLookup));
      const InternalView node{guard.data()};
      entries = node.ExtractAll();
      level = node.level();
    }
    // Insert the new child immediately right of the subtree its separator splits.
    size_t insert_at = entries.size();
    for (size_t i = 1; i < entries.size(); ++i) {
      if (CompareKeys(entries[i].key, up_key) > 0) {
        insert_at = i;
        break;
      }
    }
    entries.insert(entries.begin() + static_cast<ptrdiff_t>(insert_at),
                   InternalEntry{up_key, new_right});

    const size_t split = FeasibleSplit(entries, entries.size() / 2, InternalEntrySize);
    SLATE_CHECK(split >= 1 && split < entries.size(), "internal split point out of range");

    // AN INTERNAL SPLIT PUSHES THE MIDDLE KEY UP. It becomes the parent's
    // separator and is removed from both halves -- the new right node's leftmost
    // child has no separator above it, so its key is cleared.
    EncodedKey pushed = entries[split].key;
    std::vector<InternalEntry> left(entries.begin(),
                                    entries.begin() + static_cast<ptrdiff_t>(split));
    std::vector<InternalEntry> right(entries.begin() + static_cast<ptrdiff_t>(split),
                                     entries.end());
    right.front().key.clear();

    SLATE_ASSIGN_OR_RETURN(auto new_guard, pool_->NewPage(PageType::kBTreeInternal));
    const page_id_t new_node_id = new_guard.page_id();
    InternalPage::Initialize(new_guard.mutable_data(), new_node_id, level);
    {
      InternalPage new_node{new_guard.mutable_data()};
      SLATE_RETURN_IF_ERROR(new_node.LoadAll(right));
      SLATE_RETURN_IF_ERROR(LogSmo(new_guard.mutable_data(), new_node_id));
    }
    {
      SLATE_ASSIGN_OR_RETURN(auto guard,
                             pool_->FetchPageWrite(parent.page_id, AccessType::kLookup));
      InternalPage node{guard.mutable_data()};
      SLATE_RETURN_IF_ERROR(node.LoadAll(left));
      SLATE_RETURN_IF_ERROR(LogSmo(guard.mutable_data(), parent.page_id));
    }
    new_guard.Drop();

    up_key = std::move(pushed);
    new_right = new_node_id;
  }

  // The root split: grow the tree by one level.
  uint16_t old_level = 0;
  {
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(root_page_id(), AccessType::kLookup));
    old_level = NodeView{guard.data()}.level();
  }
  SLATE_ASSIGN_OR_RETURN(auto root_guard, pool_->NewPage(PageType::kBTreeInternal));
  const page_id_t new_root = root_guard.page_id();
  InternalPage::Initialize(root_guard.mutable_data(), new_root,
                           static_cast<uint16_t>(old_level + 1));
  InternalPage root{root_guard.mutable_data()};
  SLATE_RETURN_IF_ERROR(root.InitRoot(root_page_id(), up_key, new_right));
  SLATE_RETURN_IF_ERROR(LogSmo(root_guard.mutable_data(), new_root));
  root_guard.Drop();
  root_page_id_.store(new_root, std::memory_order_relaxed);
  // Publish before returning. The split is already durable in the log; if the
  // new root is not recorded anywhere, reopening finds the OLD root, which is
  // now an interior node -- and every lookup silently misses half the tree.
  if (root_changed_) SLATE_RETURN_IF_ERROR(root_changed_(new_root));
  return Status::Ok();
}

// ---------------------------------------------------------------------------
// Remove
// ---------------------------------------------------------------------------
Status BPlusTree::Remove(std::span<const std::byte> key) {
  // Remove takes the structure latch unconditionally.
  //
  // Not because deletes restructure often -- they rarely do -- but because
  // Rebalance touches a node, its sibling and their parent together, and
  // proving in advance that a delete will NOT rebalance requires reading the
  // node's occupancy, which is the same read the optimistic path would have to
  // redo under the lock anyway. Optimistic delete is a later refinement with a
  // smaller payoff than optimistic insert.
  std::lock_guard structure_lock(*structure_latch_);
  std::vector<PathEntry> path;
  page_id_t leaf_id = kInvalidPageId;
  SLATE_RETURN_IF_ERROR(DescendToLeaf(key, &path, &leaf_id));

  bool underfull = false;
  {
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageWrite(leaf_id, AccessType::kLookup));
    LeafPage leaf{guard.mutable_data()};
    const uint16_t index = leaf.Find(key);
    if (index == leaf.key_count()) return Status::NotFound("key not present in index");
    const RID removed = leaf.RidAt(index);
    SLATE_RETURN_IF_ERROR(leaf.RemoveAt(index));
    SLATE_RETURN_IF_ERROR(
        LogAndStamp(LogRecord::IndexDelete(txn_ != nullptr ? txn_->txn_id : kInvalidTxnId,
                                           txn_ != nullptr ? txn_->prev_lsn : kInvalidLsn,
                                           index_oid_, leaf_id, key, removed),
                    guard.mutable_data(), leaf_id));
    underfull = leaf.IsUnderfull();
  }

  // An empty root leaf is a legitimate empty tree, not an underflow.
  if (leaf_id == root_page_id() || !underfull) return Status::Ok();
  return Rebalance(&path, leaf_id);
}

// Every page changed here is logged as a full image, exactly as a split does. An
// unlogged merge is worse than a lost one: the pages reach disk in whatever order
// eviction picks, and redo of later records then lands on the wrong layout.
Status BPlusTree::Rebalance(std::vector<PathEntry>* path, page_id_t node_id) {
  while (!path->empty()) {
    const PathEntry parent_entry = path->back();
    path->pop_back();
    const page_id_t parent_id = parent_entry.page_id;
    const uint16_t index = parent_entry.child_index;

    page_id_t left_sibling = kInvalidPageId;
    page_id_t right_sibling = kInvalidPageId;
    uint16_t child_count = 0;
    bool node_is_leaf = false;
    {
      SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(parent_id, AccessType::kLookup));
      const InternalView parent{guard.data()};
      child_count = parent.child_count();
      if (index > 0) left_sibling = parent.ChildAt(static_cast<uint16_t>(index - 1));
      if (index + 1 < child_count) {
        right_sibling = parent.ChildAt(static_cast<uint16_t>(index + 1));
      }
    }
    {
      SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(node_id, AccessType::kLookup));
      node_is_leaf = NodeView{guard.data()}.is_leaf();
    }

    // Gather this node and each candidate sibling as entry lists, then decide
    // between borrowing and merging by whether both halves would fit. Working
    // in entry lists rather than in-page keeps the byte arithmetic in one place.
    bool resolved = false;
    for (int attempt = 0; attempt < 2 && !resolved; ++attempt) {
      const bool use_right = attempt == 0;
      const page_id_t sibling = use_right ? right_sibling : left_sibling;
      if (sibling == kInvalidPageId) continue;
      // The separator between the left and right of this pair.
      const uint16_t separator_index = use_right ? static_cast<uint16_t>(index + 1) : index;
      const page_id_t left_id = use_right ? node_id : sibling;
      const page_id_t right_id = use_right ? sibling : node_id;

      if (node_is_leaf) {
        std::vector<LeafEntry> left, right;
        {
          SLATE_ASSIGN_OR_RETURN(auto g, pool_->FetchPageRead(left_id, AccessType::kLookup));
          left = LeafView{g.data()}.ExtractAll();
        }
        {
          SLATE_ASSIGN_OR_RETURN(auto g, pool_->FetchPageRead(right_id, AccessType::kLookup));
          right = LeafView{g.data()}.ExtractAll();
        }
        size_t total = 0;
        for (const auto& e : left) total += LeafEntrySize(e);
        for (const auto& e : right) total += LeafEntrySize(e);

        if (total <= kNodeUsableBytes) {
          // MERGE: everything into the left node, then drop the right one.
          std::vector<LeafEntry> merged = left;
          merged.insert(merged.end(), right.begin(), right.end());
          page_id_t right_next = kInvalidPageId;
          {
            SLATE_ASSIGN_OR_RETURN(auto g, pool_->FetchPageRead(right_id, AccessType::kLookup));
            right_next = LeafView{g.data()}.next_page();
          }
          {
            SLATE_ASSIGN_OR_RETURN(auto g, pool_->FetchPageWrite(left_id, AccessType::kLookup));
            LeafPage page{g.mutable_data()};
            SLATE_RETURN_IF_ERROR(page.LoadAll(merged));
            page.set_next_page(right_next);
            SLATE_RETURN_IF_ERROR(LogSmo(g.mutable_data(), left_id));
          }
          if (right_next != kInvalidPageId) {
            SLATE_ASSIGN_OR_RETURN(auto g,
                                   pool_->FetchPageWrite(right_next, AccessType::kLookup));
            LeafPage{g.mutable_data()}.set_prev_page(left_id);
            SLATE_RETURN_IF_ERROR(LogSmo(g.mutable_data(), right_next));
          }
          {
            SLATE_ASSIGN_OR_RETURN(auto g, pool_->FetchPageWrite(parent_id, AccessType::kLookup));
            SLATE_RETURN_IF_ERROR(InternalPage{g.mutable_data()}.RemoveAt(separator_index));
            SLATE_RETURN_IF_ERROR(LogSmo(g.mutable_data(), parent_id));
          }
          SLATE_RETURN_IF_ERROR(pool_->DeletePage(right_id));
        } else {
          // BORROW: redistribute evenly, then republish the separator.
          std::vector<LeafEntry> all = left;
          all.insert(all.end(), right.begin(), right.end());
          const size_t split = FeasibleSplit(all, all.size() / 2, LeafEntrySize);
          const std::vector<LeafEntry> new_left(all.begin(),
                                                all.begin() + static_cast<ptrdiff_t>(split));
          const std::vector<LeafEntry> new_right(all.begin() + static_cast<ptrdiff_t>(split),
                                                 all.end());
          {
            SLATE_ASSIGN_OR_RETURN(auto g, pool_->FetchPageWrite(left_id, AccessType::kLookup));
            SLATE_RETURN_IF_ERROR(LeafPage{g.mutable_data()}.LoadAll(new_left));
            SLATE_RETURN_IF_ERROR(LogSmo(g.mutable_data(), left_id));
          }
          {
            SLATE_ASSIGN_OR_RETURN(auto g, pool_->FetchPageWrite(right_id, AccessType::kLookup));
            SLATE_RETURN_IF_ERROR(LeafPage{g.mutable_data()}.LoadAll(new_right));
            SLATE_RETURN_IF_ERROR(LogSmo(g.mutable_data(), right_id));
          }
          {
            SLATE_ASSIGN_OR_RETURN(auto g, pool_->FetchPageWrite(parent_id, AccessType::kLookup));
            InternalPage parent{g.mutable_data()};
            std::vector<InternalEntry> entries = parent.ExtractAll();
            entries[separator_index].key = new_right.front().key;
            SLATE_RETURN_IF_ERROR(parent.LoadAll(entries));
            SLATE_RETURN_IF_ERROR(LogSmo(g.mutable_data(), parent_id));
          }
          return Status::Ok();  // borrowing never propagates
        }
      } else {
        // Internal node. The separator between the pair comes DOWN into the
        // merged/redistributed node, because an internal node's leftmost child
        // has no separator of its own.
        std::vector<InternalEntry> left, right;
        EncodedKey separator;
        {
          SLATE_ASSIGN_OR_RETURN(auto g, pool_->FetchPageRead(parent_id, AccessType::kLookup));
          const InternalView parent{g.data()};
          const auto k = parent.KeyAt(separator_index);
          separator.assign(k.begin(), k.end());
        }
        {
          SLATE_ASSIGN_OR_RETURN(auto g, pool_->FetchPageRead(left_id, AccessType::kLookup));
          left = InternalView{g.data()}.ExtractAll();
        }
        {
          SLATE_ASSIGN_OR_RETURN(auto g, pool_->FetchPageRead(right_id, AccessType::kLookup));
          right = InternalView{g.data()}.ExtractAll();
        }
        std::vector<InternalEntry> all = left;
        right.front().key = separator;  // pull the separator down
        all.insert(all.end(), right.begin(), right.end());

        size_t total = 0;
        for (const auto& e : all) total += InternalEntrySize(e);

        if (total <= kNodeUsableBytes) {
          {
            SLATE_ASSIGN_OR_RETURN(auto g, pool_->FetchPageWrite(left_id, AccessType::kLookup));
            SLATE_RETURN_IF_ERROR(InternalPage{g.mutable_data()}.LoadAll(all));
            SLATE_RETURN_IF_ERROR(LogSmo(g.mutable_data(), left_id));
          }
          {
            SLATE_ASSIGN_OR_RETURN(auto g, pool_->FetchPageWrite(parent_id, AccessType::kLookup));
            SLATE_RETURN_IF_ERROR(InternalPage{g.mutable_data()}.RemoveAt(separator_index));
            SLATE_RETURN_IF_ERROR(LogSmo(g.mutable_data(), parent_id));
          }
          SLATE_RETURN_IF_ERROR(pool_->DeletePage(right_id));
        } else {
          const size_t split = FeasibleSplit(all, all.size() / 2, InternalEntrySize);
          std::vector<InternalEntry> new_left(all.begin(),
                                              all.begin() + static_cast<ptrdiff_t>(split));
          std::vector<InternalEntry> new_right(all.begin() + static_cast<ptrdiff_t>(split),
                                               all.end());
          // The key that lands at the boundary goes back UP to the parent.
          EncodedKey new_separator = new_right.front().key;
          new_right.front().key.clear();
          {
            SLATE_ASSIGN_OR_RETURN(auto g, pool_->FetchPageWrite(left_id, AccessType::kLookup));
            SLATE_RETURN_IF_ERROR(InternalPage{g.mutable_data()}.LoadAll(new_left));
            SLATE_RETURN_IF_ERROR(LogSmo(g.mutable_data(), left_id));
          }
          {
            SLATE_ASSIGN_OR_RETURN(auto g, pool_->FetchPageWrite(right_id, AccessType::kLookup));
            SLATE_RETURN_IF_ERROR(InternalPage{g.mutable_data()}.LoadAll(new_right));
            SLATE_RETURN_IF_ERROR(LogSmo(g.mutable_data(), right_id));
          }
          {
            SLATE_ASSIGN_OR_RETURN(auto g, pool_->FetchPageWrite(parent_id, AccessType::kLookup));
            InternalPage parent{g.mutable_data()};
            std::vector<InternalEntry> entries = parent.ExtractAll();
            entries[separator_index].key = new_separator;
            SLATE_RETURN_IF_ERROR(parent.LoadAll(entries));
            SLATE_RETURN_IF_ERROR(LogSmo(g.mutable_data(), parent_id));
          }
          return Status::Ok();
        }
      }
      resolved = true;
    }

    if (!resolved) {
      // No sibling at all: only possible for a root with one child.
      return Status::Ok();
    }

    // The parent lost an entry. Collapse the root if it is down to one child,
    // otherwise keep rebalancing upward.
    if (parent_id == root_page_id_) {
      SLATE_ASSIGN_OR_RETURN(auto g, pool_->FetchPageRead(parent_id, AccessType::kLookup));
      const InternalView parent{g.data()};
      if (parent.child_count() == 1) {
        const page_id_t only_child = parent.ChildAt(0);
        g.Drop();
        root_page_id_ = only_child;
        // Publish before freeing, for the reason a root split does -- and here
        // the old root is about to be handed to someone else.
        if (root_changed_) SLATE_RETURN_IF_ERROR(root_changed_(only_child));
        SLATE_RETURN_IF_ERROR(pool_->DeletePage(parent_id));
      }
      return Status::Ok();
    }
    {
      SLATE_ASSIGN_OR_RETURN(auto g, pool_->FetchPageRead(parent_id, AccessType::kLookup));
      if (!InternalView{g.data()}.IsUnderfull()) return Status::Ok();
    }
    node_id = parent_id;
  }
  return Status::Ok();
}

// ---------------------------------------------------------------------------
// Iteration
// ---------------------------------------------------------------------------
IndexIterator BPlusTree::Begin() const {
  auto leftmost = LeftmostLeaf();
  if (!leftmost.ok()) return IndexIterator{};
  return IndexIterator{this, leftmost.value(), 0};
}

IndexIterator BPlusTree::Last() const {
  // Walk the leaf chain to its end. Descending with a maximal key would be
  // faster, but "maximal" is not expressible for a variable-length encoded key
  // -- any sentinel could collide with a real one.
  page_id_t leaf_id = kInvalidPageId;
  if (!DescendToLeaf({}, nullptr, &leaf_id).ok()) return IndexIterator{};

  for (;;) {
    auto guard = pool_->FetchPageRead(leaf_id, AccessType::kScan);
    if (!guard.ok()) return IndexIterator{};
    const LeafView leaf{guard.value().data()};
    const page_id_t next = leaf.next_page();
    if (next == kInvalidPageId) {
      if (leaf.key_count() == 0) return IndexIterator{};
      const auto index = static_cast<uint16_t>(leaf.key_count() - 1);
      guard.value().Drop();
      return IndexIterator{this, leaf_id, index};
    }
    leaf_id = next;
  }
}

IndexIterator BPlusTree::SeekLast(std::span<const std::byte> key) const {
  // The last entry at or BEFORE `key`. LowerBound gives the first entry at or
  // after, so stepping back one lands on the entry we want -- and when
  // LowerBound returns 0, everything in this leaf is already greater, so the
  // answer lies in the predecessor.
  page_id_t leaf_id = kInvalidPageId;
  if (!DescendToLeaf(key, nullptr, &leaf_id).ok()) return IndexIterator{};
  auto guard = pool_->FetchPageRead(leaf_id, AccessType::kLookup);
  if (!guard.ok()) return IndexIterator{};

  const LeafView leaf{guard.value().data()};
  uint16_t index = leaf.LowerBound(key);
  // LowerBound may land ON an equal key; that entry is at-or-before, so keep it.
  if (index < leaf.key_count() && CompareKeys(leaf.KeyAt(index), key) == 0) {
    guard.value().Drop();
    return IndexIterator{this, leaf_id, index};
  }
  const uint16_t count = leaf.key_count();
  guard.value().Drop();

  // LowerBound returns key_count() when every entry is smaller -- the position
  // one PAST the end. Constructing an iterator there would materialise onto the
  // next page and then step back into the wrong leaf, so clamp to the last real
  // entry first. This is the case `SeekLast(<key above every entry>)`, which
  // must return the maximum rather than nothing.
  if (index >= count) {
    if (count == 0) return IndexIterator{};
    return IndexIterator{this, leaf_id, static_cast<uint16_t>(count - 1)};
  }

  IndexIterator it{this, leaf_id, index};
  --it;   // step back to the last entry strictly before `key`
  return it;
}

IndexIterator BPlusTree::Seek(std::span<const std::byte> key) const {
  page_id_t leaf_id = kInvalidPageId;
  if (!DescendToLeaf(key, nullptr, &leaf_id).ok()) return IndexIterator{};
  auto guard = pool_->FetchPageRead(leaf_id, AccessType::kLookup);
  if (!guard.ok()) return IndexIterator{};
  const uint16_t index = LeafView{guard.value().data()}.LowerBound(key);
  guard.value().Drop();
  return IndexIterator{this, leaf_id, index};
}

IndexIterator::IndexIterator(const BPlusTree* tree, page_id_t page, uint16_t index)
    : tree_(tree), page_id_(page), index_(index) {
  Materialize();
}

void IndexIterator::Materialize() {
  while (page_id_ != kInvalidPageId) {
    auto guard = tree_->pool()->FetchPageRead(page_id_, AccessType::kScan);
    if (!guard.ok()) {
      status_ = std::move(guard).status();
      page_id_ = kInvalidPageId;
      return;
    }
    const LeafView leaf{guard.value().data()};
    if (index_ < leaf.key_count()) {
      const auto k = leaf.KeyAt(index_);
      key_.assign(k.begin(), k.end());
      rid_ = leaf.RidAt(index_);
      return;
    }
    page_id_ = leaf.next_page();
    index_ = 0;
  }
  key_.clear();
  rid_ = RID{};
}

IndexIterator& IndexIterator::operator--() {
  if (page_id_ == kInvalidPageId) return *this;
  if (index_ == 0) {
    // Stepping off the front of a leaf: move to the predecessor and land on
    // its LAST entry. MaterializeBackward resolves the index once the page is
    // known, because the predecessor's key count is not visible from here.
    auto guard = tree_->pool()->FetchPageRead(page_id_, AccessType::kScan);
    if (!guard.ok()) {
      status_ = std::move(guard).status();
      page_id_ = kInvalidPageId;
      return *this;
    }
    const LeafView leaf{guard.value().data()};
    page_id_ = leaf.prev_page();
    index_ = kBeforeFirst;
  } else {
    --index_;
  }
  MaterializeBackward();
  return *this;
}

// Resolves the current position when moving backwards, skipping empty leaves.
//
// `index_ == kBeforeFirst` means "the last entry of this page, whatever that
// is" -- a sentinel rather than a real index, because the caller stepping off
// the front of a leaf does not know how many entries the predecessor holds.
void IndexIterator::MaterializeBackward() {
  while (page_id_ != kInvalidPageId) {
    auto guard = tree_->pool()->FetchPageRead(page_id_, AccessType::kScan);
    if (!guard.ok()) {
      status_ = std::move(guard).status();
      page_id_ = kInvalidPageId;
      return;
    }
    const LeafView leaf{guard.value().data()};
    if (index_ == kBeforeFirst) {
      if (leaf.key_count() == 0) {
        // An empty leaf on the way back: keep going rather than stopping, or a
        // reverse scan would terminate early on a tree with a vacated page.
        page_id_ = leaf.prev_page();
        continue;
      }
      index_ = static_cast<uint16_t>(leaf.key_count() - 1);
    }
    if (index_ < leaf.key_count()) {
      const auto k = leaf.KeyAt(index_);
      key_.assign(k.begin(), k.end());
      rid_ = leaf.RidAt(index_);
      return;
    }
    page_id_ = leaf.prev_page();
    index_ = kBeforeFirst;
  }
  // Exhausted. index_ must be RESET, not left holding the sentinel: operator==
  // compares both page and index, and End() is a default-constructed iterator
  // with index_ == 0. Leaving kBeforeFirst here made a reverse walk never
  // compare equal to End() and loop forever.
  index_ = 0;
  key_.clear();
  rid_ = RID{};
}

IndexIterator& IndexIterator::operator++() {
  if (page_id_ != kInvalidPageId) {
    ++index_;
    Materialize();
  }
  return *this;
}

// ---------------------------------------------------------------------------
// Diagnostics and validation
// ---------------------------------------------------------------------------
Result<uint32_t> BPlusTree::Height() const {
  uint32_t height = 1;
  page_id_t current = root_page_id_.load(std::memory_order_relaxed);
  for (int depth = 0; depth < 64; ++depth) {
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(current, AccessType::kLookup));
    const NodeView node{guard.data()};
    if (node.is_leaf()) return height;
    current = InternalView{guard.data()}.ChildAt(0);
    ++height;
  }
  return Status::Corruption("b+tree is deeper than 64 levels");
}

Result<uint64_t> BPlusTree::CountEntries() const {
  uint64_t count = 0;
  for (auto it = Begin(); it != End(); ++it) {
    SLATE_RETURN_IF_ERROR(it.status());
    ++count;
  }
  return count;
}

Result<uint32_t> BPlusTree::CountPages() const {
  std::vector<page_id_t> frontier{root_page_id_};
  uint32_t pages = 0;
  while (!frontier.empty()) {
    const page_id_t current = frontier.back();
    frontier.pop_back();
    ++pages;
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(current, AccessType::kScan));
    const NodeView node{guard.data()};
    if (node.is_leaf()) continue;
    const InternalView internal{guard.data()};
    for (uint16_t i = 0; i < internal.child_count(); ++i) {
      frontier.push_back(internal.ChildAt(i));
    }
  }
  return pages;
}

Result<double> BPlusTree::LeafFillFactor() const {
  SLATE_ASSIGN_OR_RETURN(const page_id_t first, LeftmostLeaf());
  page_id_t current = first;
  uint64_t leaves = 0;
  double total_fill = 0.0;
  while (current != kInvalidPageId) {
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(current, AccessType::kScan));
    const LeafView leaf{guard.data()};
    total_fill += static_cast<double>(leaf.UsedBytes()) / static_cast<double>(kNodeUsableBytes);
    ++leaves;
    current = leaf.next_page();
  }
  return leaves == 0 ? 0.0 : total_fill / static_cast<double>(leaves);
}

Status BPlusTree::Validate() const {
  uint32_t leaf_depth = 0;
  SLATE_RETURN_IF_ERROR(ValidateSubtree(root_page_id_, {}, false, {}, false,
                                        /*expected_level=*/0xFFFF, /*is_root=*/true,
                                        &leaf_depth, 0));

  // The sibling chain must visit every leaf exactly once, in ascending key
  // order. This catches split and merge bugs that leave the tree structurally
  // plausible but the chain broken -- which a top-down walk alone would miss.
  SLATE_ASSIGN_OR_RETURN(const page_id_t first, LeftmostLeaf());
  page_id_t current = first;
  page_id_t previous = kInvalidPageId;
  EncodedKey last_key;
  bool have_last = false;
  uint64_t chain_leaves = 0;

  while (current != kInvalidPageId) {
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(current, AccessType::kScan));
    const LeafView leaf{guard.data()};
    if (leaf.prev_page() != previous) {
      return Status::Corruption("leaf " + std::to_string(current) + " has prev=" +
                                std::to_string(leaf.prev_page()) + ", expected " +
                                std::to_string(previous));
    }
    for (uint16_t i = 0; i < leaf.key_count(); ++i) {
      const auto k = leaf.KeyAt(i);
      if (have_last && CompareKeys(last_key, k) >= 0) {
        return Status::Corruption("leaf chain keys are not ascending at leaf " +
                                  std::to_string(current) + " index " + std::to_string(i));
      }
      last_key.assign(k.begin(), k.end());
      have_last = true;
    }
    previous = current;
    current = leaf.next_page();
    if (++chain_leaves > 1u << 24) return Status::Corruption("leaf sibling chain has a cycle");
  }
  return Status::Ok();
}

Status BPlusTree::ValidateSubtree(page_id_t page_id, std::span<const std::byte> lower_bound,
                                  bool has_lower, std::span<const std::byte> upper_bound,
                                  bool has_upper, uint16_t expected_level, bool is_root,
                                  uint32_t* leaf_depth, uint32_t depth) const {
  if (depth > 64) return Status::Corruption("b+tree deeper than 64 levels");
  SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(page_id, AccessType::kScan));
  const NodeView node{guard.data()};

  if (expected_level != 0xFFFF && node.level() != expected_level) {
    return Status::Corruption("node " + std::to_string(page_id) + " has level " +
                              std::to_string(node.level()) + ", expected " +
                              std::to_string(expected_level));
  }

  if (node.is_leaf()) {
    // Every leaf must be at the same depth: that is what "balanced" means.
    if (*leaf_depth == 0) {
      *leaf_depth = depth + 1;
    } else if (*leaf_depth != depth + 1) {
      return Status::Corruption("leaf " + std::to_string(page_id) + " is at depth " +
                                std::to_string(depth + 1) + ", expected " +
                                std::to_string(*leaf_depth));
    }
    const LeafView leaf{guard.data()};
    for (uint16_t i = 0; i < leaf.key_count(); ++i) {
      const auto k = leaf.KeyAt(i);
      if (i > 0 && CompareKeys(leaf.KeyAt(static_cast<uint16_t>(i - 1)), k) >= 0) {
        return Status::Corruption("leaf " + std::to_string(page_id) + " keys out of order at " +
                                  std::to_string(i));
      }
      if (has_lower && CompareKeys(k, lower_bound) < 0) {
        return Status::Corruption("leaf " + std::to_string(page_id) + " key below its separator");
      }
      if (has_upper && CompareKeys(k, upper_bound) >= 0) {
        return Status::Corruption("leaf " + std::to_string(page_id) +
                                  " key at or above its upper separator");
      }
    }
    if (!is_root && leaf.IsUnderfull() && leaf.key_count() == 0) {
      return Status::Corruption("non-root leaf " + std::to_string(page_id) + " is empty");
    }
    return Status::Ok();
  }

  const InternalView internal{guard.data()};
  if (internal.child_count() < 2 && !is_root) {
    return Status::Corruption("non-root internal node " + std::to_string(page_id) + " has " +
                              std::to_string(internal.child_count()) + " children");
  }
  for (uint16_t i = 2; i < internal.child_count(); ++i) {
    if (CompareKeys(internal.KeyAt(static_cast<uint16_t>(i - 1)), internal.KeyAt(i)) >= 0) {
      return Status::Corruption("internal node " + std::to_string(page_id) +
                                " separators out of order at " + std::to_string(i));
    }
  }

  // Recurse with each child's key range narrowed by its surrounding separators.
  for (uint16_t i = 0; i < internal.child_count(); ++i) {
    std::span<const std::byte> child_lower = lower_bound;
    bool child_has_lower = has_lower;
    if (i >= 1) {
      child_lower = internal.KeyAt(i);
      child_has_lower = true;
    }
    std::span<const std::byte> child_upper = upper_bound;
    bool child_has_upper = has_upper;
    if (i + 1 < internal.child_count()) {
      child_upper = internal.KeyAt(static_cast<uint16_t>(i + 1));
      child_has_upper = true;
    }
    SLATE_RETURN_IF_ERROR(ValidateSubtree(
        internal.ChildAt(i), child_lower, child_has_lower, child_upper, child_has_upper,
        static_cast<uint16_t>(internal.level() - 1), /*is_root=*/false, leaf_depth, depth + 1));
  }
  return Status::Ok();
}

}  // namespace slate
