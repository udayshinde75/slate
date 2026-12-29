#include "b_plus_tree.h"

#include "../common/macros.h"

#include <algorithm>
#include <cstring>
#include <deque>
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
  // The page may have no leaf layout: it was only just made addressable, or it was
  // freed after this record, and perhaps allocated again, which wipes it on disk at
  // once. In the second case what this rebuilds is part of a leaf that nothing
  // refers to, or that a later record replaces whole. It always fits, being less
  // than the leaf once held.
  if (PageHeader::Decode(page_bytes).page_type != PageType::kBTreeLeaf ||
      LeafView{page_bytes}.free_ptr() == 0) {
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

// ---------------------------------------------------------------------------
// Structure changes
// ---------------------------------------------------------------------------
// One split or merge, however many levels it reaches.
//
// Each page involved is write-latched when first touched and stays latched, but
// the work is done on private copies. Install() then writes ONE log record
// holding every changed page and only afterwards copies them into place. Two
// things follow:
//
//   - a crash finds the whole change in the log or none of it, never a sibling
//     its parent does not know about;
//   - an error part way (no frame, no disk) leaves the tree exactly as it was.
//
// Holding several latches cannot deadlock: only one structure change runs at a
// time, and everything else in the tree holds at most one latch.
class BPlusTree::StructureChange {
 public:
  struct Page {
    page_id_t id = kInvalidPageId;
    WritePageGuard guard;
    std::vector<std::byte> image;
    bool fresh = false;
    bool freed = false;
  };

  explicit StructureChange(BPlusTree* tree) : tree_(tree) {}
  StructureChange(const StructureChange&) = delete;
  StructureChange& operator=(const StructureChange&) = delete;
  ~StructureChange() {
    if (installed_) return;
    for (Page& page : pages_) {
      if (!page.fresh) continue;
      page.guard.Drop();
      (void)tree_->pool_->DeletePage(page.id);   // never referred to by anything
    }
  }

  // The working copy of a page, latching it on first use. Stays valid.
  Result<Page*> Fetch(page_id_t id) {
    for (Page& page : pages_) {
      if (page.id == id) return &page;
    }
    SLATE_ASSIGN_OR_RETURN(auto guard, tree_->pool_->FetchPageWrite(id, AccessType::kLookup));
    return Add(id, std::move(guard), /*fresh=*/false);
  }

  Result<Page*> Allocate(PageType type) {
    SLATE_ASSIGN_OR_RETURN(auto guard, tree_->pool_->NewPage(type));
    const page_id_t id = guard.page_id();
    return Add(id, WritePageGuard{std::move(guard)}, /*fresh=*/true);
  }

  // The page is no longer part of the tree. Its latch is kept until Install().
  static void Free(Page* page) { page->freed = true; }

  Status Install() {
    LogManager* log = tree_->log_;
    TxnContext* txn = tree_->txn_;
    lsn_t lsn = kInvalidLsn;
    if (log != nullptr) {
      LogRecord record = LogRecord::BTreeSmo(txn != nullptr ? txn->txn_id : kInvalidTxnId,
                                             txn != nullptr ? txn->prev_lsn : kInvalidLsn);
      for (const Page& page : pages_) {
        if (!page.freed) record.AddPageImage(page.id, page.image);
      }
      SLATE_ASSIGN_OR_RETURN(lsn, log->Append(record));
      if (txn != nullptr) txn->prev_lsn = lsn;
    }
    installed_ = true;
    tree_->structure_->changes.fetch_add(1, std::memory_order_acq_rel);

    for (Page& page : pages_) {
      if (page.freed) continue;
      auto bytes = page.guard.mutable_data();
      std::memcpy(bytes.data(), page.image.data(), page.image.size());
      if (log != nullptr) {
        PageHeader header = PageHeader::Decode(bytes);
        header.lsn = lsn;
        header.Encode(bytes);
        SealPage(bytes, page.id);
      }
    }
    // Everything is in place before anything is let go.
    for (Page& page : pages_) page.guard.Drop();
    for (const Page& page : pages_) {
      if (page.freed) SLATE_RETURN_IF_ERROR(tree_->pool_->DeletePageAfter(page.id, lsn));
    }
    return Status::Ok();
  }

 private:
  Page* Add(page_id_t id, WritePageGuard guard, bool fresh) {
    Page& page = pages_.emplace_back();
    page.id = id;
    page.guard = std::move(guard);
    page.image.assign(page.guard.data().begin(), page.guard.data().end());
    page.fresh = fresh;
    return &page;
  }

  BPlusTree* tree_;
  std::deque<Page> pages_;   // a deque: Page* must survive later additions
  bool installed_ = false;
};

Result<BPlusTree> BPlusTree::Create(BufferPoolManager* pool, KeySchema key_schema,
                                    LogManager* log) {
  SLATE_CHECK(pool != nullptr, "b+tree needs a buffer pool");
  BPlusTree tree{pool, kInvalidPageId, std::move(key_schema)};
  tree.set_log(log);
  StructureChange change{&tree};
  SLATE_ASSIGN_OR_RETURN(auto* root, change.Allocate(PageType::kBTreeLeaf));
  LeafPage::Initialize(root->image, root->id);
  tree.root_page_id_ = root->id;
  SLATE_RETURN_IF_ERROR(change.Install());
  return tree;
}

BPlusTree BPlusTree::Open(BufferPoolManager* pool, page_id_t root, KeySchema key_schema) {
  return BPlusTree{pool, root, std::move(key_schema)};
}

// ---------------------------------------------------------------------------
// Descent
// ---------------------------------------------------------------------------
// Every descent passes the same few pages at the top. They are read without a pin
// or a latch when the pool allows it, and otherwise the ordinary way, after which
// it does. Either way the page is let go before the next one is looked at.
Result<std::optional<BPlusTree::Step>> BPlusTree::StepDown(page_id_t page,
                                                           std::span<const std::byte> key,
                                                           ReadPageGuard* leaf) const {
  Step step;
  const auto choose = [&](std::span<const std::byte> bytes) {
    const InternalView node{bytes};
    step.child_index = node.FindChildIndex(key);
    step.child = node.ChildAt(step.child_index);
    step.level = node.level();
  };
  if (pool_->TryReadUnpinned(page, choose)) return std::optional{step};

  SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(page, AccessType::kLookup));
  // Read by itself: the rest of the header is written when the page is sealed.
  const auto type = static_cast<PageType>(LoadU16(guard.data().data() + 16));
  if (type != PageType::kBTreeLeaf && type != PageType::kBTreeInternal) {
    return Status::Corruption("page " + std::to_string(page) + " is not part of an index");
  }
  if (NodeView{guard.data()}.is_leaf()) {
    if (leaf != nullptr) *leaf = std::move(guard);
    return std::optional<Step>{};
  }
  if (InternalView{guard.data()}.child_count() == 0) {
    return Status::Corruption("internal node " + std::to_string(page) + " has no children");
  }
  choose(guard.data());
  pool_->AllowUnpinnedReads(guard);
  return std::optional{step};
}

Status BPlusTree::DescendToLeaf(std::span<const std::byte> key, std::vector<PathEntry>* path,
                                page_id_t* leaf_out) const {
  page_id_t current = root_page_id_;
  for (int depth = 0; depth < 64; ++depth) {
    SLATE_ASSIGN_OR_RETURN(const auto step, StepDown(current, key, nullptr));
    if (!step.has_value()) {
      *leaf_out = current;
      return Status::Ok();
    }
    if (path != nullptr) path->push_back(PathEntry{current, step->child_index});
    current = step->child;
    // The children of the lowest internal level are leaves: named, not read.
    if (step->level == 1) {
      *leaf_out = current;
      return Status::Ok();
    }
  }
  return Status::Corruption("b+tree descent exceeded 64 levels; the tree has a cycle");
}

Result<page_id_t> BPlusTree::LeftmostLeaf() const {
  page_id_t current = root_page_id_;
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
  SLATE_ASSIGN_OR_RETURN(auto guard, FindLeaf(key));
  const LeafView leaf{guard.data()};
  const uint16_t index = leaf.Find(key);
  if (index == leaf.key_count()) return Status::NotFound("key not present in index");
  return leaf.RidAt(index);
}

// The descent lets go of each page before taking the next, so the leaf it names
// may have split, been merged away, or been the root and become an internal node
// by the time it is latched. Structure::changes tells.
Result<ReadPageGuard> BPlusTree::FindLeaf(std::span<const std::byte> key) const {
  for (int descent = 0; descent < kDescents; ++descent) {
    const uint64_t changes = structure_->changes.load(std::memory_order_acquire);
    page_id_t current = root_page_id_;
    for (int depth = 0; depth < 64; ++depth) {
      ReadPageGuard leaf;
      const auto step = StepDown(current, key, &leaf);
      if (step.ok() && step.value().has_value()) {
        current = step.value()->child;
        continue;
      }
      if (structure_->changes.load(std::memory_order_acquire) != changes) break;
      if (!step.ok()) return step.status();
      return leaf;
    }
  }
  std::lock_guard structure_lock(structure_->latch);
  page_id_t leaf_id = kInvalidPageId;
  SLATE_RETURN_IF_ERROR(DescendToLeaf(key, nullptr, &leaf_id));
  return pool_->FetchPageRead(leaf_id, AccessType::kLookup);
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
  // moves on, so the leaf it names may have split, or have been merged away, by
  // the time we latch it. That is what Structure::changes is compared for.
  bool full = false;
  for (int descent = 0; descent < kDescents && !full; ++descent) {
    const uint64_t changes = structure_->changes.load(std::memory_order_acquire);
    page_id_t leaf_id = kInvalidPageId;
    const Status descended = DescendToLeaf(key, nullptr, &leaf_id);
    // Not marked as changed yet: it may not be a page of this tree any more.
    auto latched = descended.ok() ? pool_->FetchPageWrite(leaf_id, AccessType::kLookup)
                                  : Result<WritePageGuard>{descended};
    if (structure_->changes.load(std::memory_order_acquire) != changes) continue;
    if (!latched.ok()) return latched.status();
    WritePageGuard guard = std::move(latched).value();
    LeafPage leaf{guard.mutable_data()};
    if (leaf.Find(key) != leaf.key_count()) {
      return Status{StatusCode::kConstraintViolation, "duplicate key in unique index"};
    }
    const Status inserted = leaf.Insert(key, rid);
    if (inserted.ok()) {
      return LogAndStamp(LogRecord::IndexInsert(txn_ != nullptr ? txn_->txn_id : kInvalidTxnId,
                                                txn_ != nullptr ? txn_->prev_lsn : kInvalidLsn,
                                                root_page_id(), leaf_id, key, rid),
                         guard.mutable_data(), leaf_id);
    }
    if (inserted.code() != StatusCode::kOutOfRange) return inserted;
    full = true;   // it needs a split, and that the structure latch
  }

  // --- pessimistic retry --------------------------------------------------
  //
  // Everything above is released before this is taken. Re-descend under it,
  // because the tree may have changed while the optimistic attempt ran.
  std::lock_guard structure_lock(structure_->latch);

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
                                                root_page_id(), leaf_id, key, rid),
                         guard.mutable_data(), leaf_id);
    }
    if (inserted.code() != StatusCode::kOutOfRange) return inserted;
  }
  return SplitLeafAndInsert(leaf_id, key, rid, &path);
}

Status BPlusTree::SplitLeafAndInsert(page_id_t leaf_id, std::span<const std::byte> key, RID rid,
                                     std::vector<PathEntry>* path) {
  StructureChange change{this};
  SLATE_ASSIGN_OR_RETURN(auto* node, change.Fetch(leaf_id));
  std::vector<LeafEntry> entries = LeafView{node->image}.ExtractAll();
  const page_id_t old_next = LeafView{node->image}.next_page();
  const bool is_rightmost = old_next == kInvalidPageId;

  // Place the new entry in sorted position, then decide where to cut.
  const auto at = std::lower_bound(entries.begin(), entries.end(), key,
                                   [](const LeafEntry& e, std::span<const std::byte> k) {
                                     return CompareKeys(e.key, k) < 0;
                                   });
  if (at != entries.end() && CompareKeys(at->key, key) == 0) {
    // Another writer got here between the caller's check and our latch.
    return Status{StatusCode::kConstraintViolation, "duplicate key in unique index"};
  }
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

  // The root keeps its page for the life of the index, so that nothing outside
  // the tree ever has to be told it moved. When it splits, both halves go to new
  // pages and the root becomes their parent.
  const bool is_root = leaf_id == root_page_id();
  auto* left_node = node;
  if (is_root) {
    SLATE_ASSIGN_OR_RETURN(left_node, change.Allocate(PageType::kBTreeLeaf));
    LeafPage::Initialize(left_node->image, left_node->id);
  }
  SLATE_ASSIGN_OR_RETURN(auto* right_node, change.Allocate(PageType::kBTreeLeaf));
  LeafPage::Initialize(right_node->image, right_node->id);

  LeafPage right_leaf{right_node->image};
  SLATE_RETURN_IF_ERROR(right_leaf.LoadAll(right));
  right_leaf.set_next_page(old_next);
  right_leaf.set_prev_page(left_node->id);
  LeafPage left_leaf{left_node->image};
  SLATE_RETURN_IF_ERROR(left_leaf.LoadAll(left));
  left_leaf.set_next_page(right_node->id);
  if (old_next != kInvalidPageId) {
    SLATE_ASSIGN_OR_RETURN(auto* successor, change.Fetch(old_next));
    LeafPage{successor->image}.set_prev_page(right_node->id);
  }

  // A LEAF SPLIT COPIES THE SEPARATOR UP: the key remains in the right leaf,
  // because leaves hold all the data. Contrast InsertIntoParent, where an
  // internal split PUSHES its middle key up and removes it from both halves.
  // Getting these two backwards is the classic B+ tree bug -- the tree looks
  // correct for hundreds of inserts and then loses a key.
  const EncodedKey separator = right.front().key;
  if (is_root) {
    InternalPage::Initialize(node->image, node->id, /*level=*/1);
    SLATE_RETURN_IF_ERROR(
        InternalPage{node->image}.InitRoot(left_node->id, separator, right_node->id));
  } else {
    SLATE_RETURN_IF_ERROR(InsertIntoParent(&change, path, separator, right_node->id));
  }

  // The images carry the new key, which is enough for redo. But they are
  // redo-only, so without this record undo would never learn that the key was
  // inserted, and a rollback would leave it behind. Logged BEFORE the images: a
  // crash in between undoes an insert that never happened, which is a no-op.
  if (log_ != nullptr && txn_ != nullptr) {
    LogRecord inserted = LogRecord::IndexInsert(txn_->txn_id, txn_->prev_lsn, root_page_id(),
                                                leaf_id, key, rid);
    inserted.flags |= LogRecord::kUndoOnly;
    SLATE_ASSIGN_OR_RETURN(txn_->prev_lsn, log_->Append(inserted));
  }
  return change.Install();
}

Status BPlusTree::InsertIntoParent(StructureChange* change, std::vector<PathEntry>* path,
                                   const EncodedKey& separator, page_id_t right_child) {
  EncodedKey up_key = separator;
  page_id_t new_right = right_child;

  while (!path->empty()) {
    const page_id_t parent_id = path->back().page_id;
    path->pop_back();
    SLATE_ASSIGN_OR_RETURN(auto* parent, change->Fetch(parent_id));

    const Status inserted = InternalPage{parent->image}.InsertChild(up_key, new_right);
    if (inserted.ok()) return Status::Ok();
    if (inserted.code() != StatusCode::kOutOfRange) return inserted;

    // Full: split this internal node.
    std::vector<InternalEntry> entries = InternalView{parent->image}.ExtractAll();
    const uint16_t level = InternalView{parent->image}.level();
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
    const std::vector<InternalEntry> left(entries.begin(),
                                          entries.begin() + static_cast<ptrdiff_t>(split));
    std::vector<InternalEntry> right(entries.begin() + static_cast<ptrdiff_t>(split),
                                     entries.end());
    right.front().key.clear();

    const bool is_root = parent_id == root_page_id();
    auto* left_node = parent;
    if (is_root) {
      SLATE_ASSIGN_OR_RETURN(left_node, change->Allocate(PageType::kBTreeInternal));
      InternalPage::Initialize(left_node->image, left_node->id, level);
    }
    SLATE_ASSIGN_OR_RETURN(auto* right_node, change->Allocate(PageType::kBTreeInternal));
    InternalPage::Initialize(right_node->image, right_node->id, level);
    SLATE_RETURN_IF_ERROR(InternalPage{right_node->image}.LoadAll(right));
    SLATE_RETURN_IF_ERROR(InternalPage{left_node->image}.LoadAll(left));
    if (is_root) {
      InternalPage::Initialize(parent->image, parent->id, static_cast<uint16_t>(level + 1));
      return InternalPage{parent->image}.InitRoot(left_node->id, pushed, right_node->id);
    }
    up_key = std::move(pushed);
    new_right = right_node->id;
  }
  return Status::Corruption("an index split ran out of parents before reaching the root");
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
  std::lock_guard structure_lock(structure_->latch);
  std::vector<PathEntry> path;
  page_id_t leaf_id = kInvalidPageId;
  SLATE_RETURN_IF_ERROR(DescendToLeaf(key, &path, &leaf_id));

  // Found before anything is changed, so that a removal which must also merge is
  // one structure change from the start.
  RID removed;
  {
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageWrite(leaf_id, AccessType::kLookup));
    LeafPage leaf{guard.mutable_data()};
    const uint16_t index = leaf.Find(key);
    if (index == leaf.key_count()) return Status::NotFound("key not present in index");
    removed = leaf.RidAt(index);

    // An empty root leaf is a legitimate empty tree, not an underflow.
    const size_t used_after = leaf.UsedBytes() - key.size() - kLeafSlotSize;
    if (leaf_id == root_page_id() || used_after * 2 >= kNodeUsableBytes) {
      SLATE_RETURN_IF_ERROR(leaf.RemoveAt(index));
      return LogAndStamp(LogRecord::IndexDelete(txn_ != nullptr ? txn_->txn_id : kInvalidTxnId,
                                                txn_ != nullptr ? txn_->prev_lsn : kInvalidLsn,
                                                root_page_id(), leaf_id, key, removed),
                         guard.mutable_data(), leaf_id);
    }
  }

  StructureChange change{this};
  SLATE_ASSIGN_OR_RETURN(auto* node, change.Fetch(leaf_id));
  LeafPage leaf{node->image};
  // Looked up again: an insert into this leaf may have moved it meanwhile.
  const uint16_t index = leaf.Find(key);
  if (index == leaf.key_count()) return Status::NotFound("key not present in index");
  SLATE_RETURN_IF_ERROR(leaf.RemoveAt(index));
  SLATE_RETURN_IF_ERROR(Rebalance(&change, &path, leaf_id));

  // For undo alone, as in SplitLeafAndInsert.
  if (log_ != nullptr && txn_ != nullptr) {
    LogRecord record = LogRecord::IndexDelete(txn_->txn_id, txn_->prev_lsn, root_page_id(),
                                              leaf_id, key, removed);
    record.flags |= LogRecord::kUndoOnly;
    SLATE_ASSIGN_OR_RETURN(txn_->prev_lsn, log_->Append(record));
  }
  return change.Install();
}

Status BPlusTree::Rebalance(StructureChange* change, std::vector<PathEntry>* path,
                            page_id_t node_id) {
  while (!path->empty()) {
    const PathEntry parent_entry = path->back();
    path->pop_back();
    const page_id_t parent_id = parent_entry.page_id;
    const uint16_t index = parent_entry.child_index;

    SLATE_ASSIGN_OR_RETURN(auto* parent, change->Fetch(parent_id));
    const uint16_t child_count = InternalView{parent->image}.child_count();
    // No sibling at all: only possible for a root with one child.
    if (child_count < 2) return Status::Ok();

    // Pair the node with its right sibling, or its left one if it is the last.
    const bool use_right = index + 1 < child_count;
    // The separator between the left and right of this pair.
    const uint16_t separator_index = use_right ? static_cast<uint16_t>(index + 1) : index;
    const page_id_t sibling_id = InternalView{parent->image}.ChildAt(
        static_cast<uint16_t>(use_right ? index + 1 : index - 1));
    SLATE_ASSIGN_OR_RETURN(auto* node, change->Fetch(node_id));
    SLATE_ASSIGN_OR_RETURN(auto* sibling, change->Fetch(sibling_id));
    auto* left_node = use_right ? node : sibling;
    auto* right_node = use_right ? sibling : node;

    // A borrow replaces the separator, and a longer one may not fit a full
    // parent. Then nothing is shared and the node stays sparse, which costs
    // space and breaks nothing.
    const auto separator_fits = [&](const EncodedKey& replacement) {
      const std::vector<InternalEntry> entries = InternalView{parent->image}.ExtractAll();
      size_t total = replacement.size() - entries[separator_index].key.size();
      for (const auto& e : entries) total += InternalEntrySize(e);
      return total <= kNodeUsableBytes;
    };

    // Work in entry lists rather than in-page, which keeps the byte arithmetic in
    // one place: merge if everything fits in one node, otherwise share evenly.
    bool merged = false;
    EncodedKey new_separator;
    if (NodeView{node->image}.is_leaf()) {
      std::vector<LeafEntry> all = LeafView{left_node->image}.ExtractAll();
      const std::vector<LeafEntry> right = LeafView{right_node->image}.ExtractAll();
      all.insert(all.end(), right.begin(), right.end());
      size_t total = 0;
      for (const auto& e : all) total += LeafEntrySize(e);

      LeafPage left_leaf{left_node->image};
      if (total <= kNodeUsableBytes) {
        const page_id_t right_next = LeafView{right_node->image}.next_page();
        SLATE_RETURN_IF_ERROR(left_leaf.LoadAll(all));
        left_leaf.set_next_page(right_next);
        if (right_next != kInvalidPageId) {
          SLATE_ASSIGN_OR_RETURN(auto* successor, change->Fetch(right_next));
          LeafPage{successor->image}.set_prev_page(left_node->id);
        }
        merged = true;
      } else {
        const size_t split = FeasibleSplit(all, all.size() / 2, LeafEntrySize);
        new_separator = all[split].key;
        if (!separator_fits(new_separator)) return Status::Ok();
        SLATE_RETURN_IF_ERROR(left_leaf.LoadAll(std::span{all}.first(split)));
        SLATE_RETURN_IF_ERROR(
            LeafPage{right_node->image}.LoadAll(std::span{all}.subspan(split)));
      }
    } else {
      // Internal node. The separator between the pair comes DOWN into the
      // merged/redistributed node, because an internal node's leftmost child
      // has no separator of its own.
      std::vector<InternalEntry> all = InternalView{left_node->image}.ExtractAll();
      std::vector<InternalEntry> right = InternalView{right_node->image}.ExtractAll();
      const auto separator = InternalView{parent->image}.KeyAt(separator_index);
      right.front().key.assign(separator.begin(), separator.end());
      all.insert(all.end(), right.begin(), right.end());
      size_t total = 0;
      for (const auto& e : all) total += InternalEntrySize(e);

      if (total <= kNodeUsableBytes) {
        SLATE_RETURN_IF_ERROR(InternalPage{left_node->image}.LoadAll(all));
        merged = true;
      } else {
        const size_t split = FeasibleSplit(all, all.size() / 2, InternalEntrySize);
        // The key that lands at the boundary goes back UP to the parent.
        new_separator = std::move(all[split].key);
        if (!separator_fits(new_separator)) return Status::Ok();
        all[split].key.clear();
        SLATE_RETURN_IF_ERROR(
            InternalPage{left_node->image}.LoadAll(std::span{all}.first(split)));
        SLATE_RETURN_IF_ERROR(
            InternalPage{right_node->image}.LoadAll(std::span{all}.subspan(split)));
      }
    }

    if (!merged) {   // the parent keeps both children; borrowing never propagates
      std::vector<InternalEntry> entries = InternalView{parent->image}.ExtractAll();
      entries[separator_index].key = std::move(new_separator);
      return InternalPage{parent->image}.LoadAll(entries);
    }

    StructureChange::Free(right_node);
    SLATE_RETURN_IF_ERROR(InternalPage{parent->image}.RemoveAt(separator_index));

    if (parent_id == root_page_id()) {
      // Down to one child: the root takes over its content, for the reason given
      // in SplitLeafAndInsert.
      if (InternalView{parent->image}.child_count() == 1) {
        if (NodeView{left_node->image}.is_leaf()) {
          const std::vector<LeafEntry> entries = LeafView{left_node->image}.ExtractAll();
          LeafPage::Initialize(parent->image, parent_id);
          SLATE_RETURN_IF_ERROR(LeafPage{parent->image}.LoadAll(entries));
        } else {
          const std::vector<InternalEntry> entries =
              InternalView{left_node->image}.ExtractAll();
          InternalPage::Initialize(parent->image, parent_id,
                                   InternalView{left_node->image}.level());
          SLATE_RETURN_IF_ERROR(InternalPage{parent->image}.LoadAll(entries));
        }
        StructureChange::Free(left_node);
      }
      return Status::Ok();
    }
    if (!InternalView{parent->image}.IsUnderfull()) return Status::Ok();
    node_id = parent_id;
  }
  return Status::Ok();
}

// ---------------------------------------------------------------------------
// Iteration
// ---------------------------------------------------------------------------
IndexIterator BPlusTree::Begin() const {
  auto leftmost = LeftmostLeaf();
  if (!leftmost.ok()) return IndexIterator{leftmost.status()};
  return IndexIterator{this, leftmost.value(), 0};
}

IndexIterator BPlusTree::Last() const {
  // Walk the leaf chain to its end. Descending with a maximal key would be
  // faster, but "maximal" is not expressible for a variable-length encoded key
  // -- any sentinel could collide with a real one.
  page_id_t leaf_id = kInvalidPageId;
  if (Status s = DescendToLeaf({}, nullptr, &leaf_id); !s.ok()) return IndexIterator{s};

  for (;;) {
    auto guard = pool_->FetchPageRead(leaf_id, AccessType::kScan);
    if (!guard.ok()) return IndexIterator{guard.status()};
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
  auto guard = FindLeaf(key);
  if (!guard.ok()) return IndexIterator{guard.status()};
  const page_id_t leaf_id = guard.value().page_id();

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
  auto guard = FindLeaf(key);
  if (!guard.ok()) return IndexIterator{guard.status()};
  const page_id_t leaf_id = guard.value().page_id();
  const LeafView leaf{guard.value().data()};
  const uint16_t index = leaf.LowerBound(key);
  if (index < leaf.key_count()) {   // the usual case, and the page is at hand
    IndexIterator it;
    it.tree_ = this;
    it.page_id_ = leaf_id;
    it.index_ = index;
    const auto found = leaf.KeyAt(index);
    it.key_.assign(found.begin(), found.end());
    it.rid_ = leaf.RidAt(index);
    return it;
  }
  guard.value().Drop();
  return IndexIterator{this, leaf_id, index};
}

IndexIterator::IndexIterator(const BPlusTree* tree, page_id_t page, uint16_t index)
    : tree_(tree), page_id_(page), index_(index) {
  Materialize();
}

// An iterator holds no latch between steps, so a split of the root can turn the
// leaf it stands on into an internal node. Say so rather than read it as a leaf.
bool IndexIterator::CheckIsLeaf(std::span<const std::byte> page) {
  if (NodeView{page}.is_leaf()) return true;
  status_ = Status::Corruption("the index was restructured under a scan");
  page_id_ = kInvalidPageId;
  index_ = 0;
  return false;
}

void IndexIterator::Materialize() {
  while (page_id_ != kInvalidPageId) {
    auto guard = tree_->pool()->FetchPageRead(page_id_, AccessType::kScan);
    if (!guard.ok()) {
      status_ = std::move(guard).status();
      page_id_ = kInvalidPageId;
      return;
    }
    if (!CheckIsLeaf(guard.value().data())) return;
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
    if (!CheckIsLeaf(guard.value().data())) return *this;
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
    if (!CheckIsLeaf(guard.value().data())) return;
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
  page_id_t current = root_page_id_;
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
  auto it = Begin();
  for (; it != End(); ++it) ++count;
  SLATE_RETURN_IF_ERROR(it.status());
  return count;
}

Result<uint32_t> BPlusTree::CountPages() const {
  SLATE_ASSIGN_OR_RETURN(const std::vector<page_id_t> pages, PageIds());
  return static_cast<uint32_t>(pages.size());
}

Result<std::vector<page_id_t>> BPlusTree::PageIds() const {
  std::vector<page_id_t> pages{root_page_id_};
  std::vector<page_id_t> leaves;
  for (size_t next = 0; next < pages.size(); ++next) {
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(pages[next], AccessType::kScan));
    const InternalView node{guard.data()};
    if (node.is_leaf()) continue;
    // The children of the lowest internal level are leaves: named, not read.
    for (uint16_t i = 0; i < node.child_count(); ++i) {
      if (node.level() == 1) {
        leaves.push_back(node.ChildAt(i));
      } else {
        pages.push_back(node.ChildAt(i));
      }
    }
  }
  pages.insert(pages.end(), leaves.begin(), leaves.end());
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
  // A split half seen, half not would look like damage.
  std::lock_guard structure_lock(structure_->latch);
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
  // A copy, so that no latch is held on the way down: see StructureChange.
  std::vector<std::byte> page;
  {
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(page_id, AccessType::kScan));
    page.assign(guard.data().begin(), guard.data().end());
  }
  const NodeView node{page};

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
    const LeafView leaf{page};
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

  const InternalView internal{page};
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
