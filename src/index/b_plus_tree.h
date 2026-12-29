// B+ tree index over memcmp-comparable keys.
//
// The tree is a map from unique byte-string keys to RIDs. It knows nothing
// about SQL types: KeyCodec has already reduced every schema, direction and
// null placement to bytes, so there is exactly one comparison function.
//
// NON-UNIQUE INDEXES: the caller appends the RID to the user key (see
// AppendRid). Every stored key is then distinct, which removes duplicate
// handling from the tree entirely -- a delete becomes a point delete rather
// than a scan over equal keys, and a lookup on the user key becomes a prefix
// scan. That is why this class can insist on unique keys.
//
// Threads may share a tree object. Lookups and most inserts latch only the leaf;
// splits, merges and removals go one at a time. Two objects opened on the same
// index know nothing of each other's splits and merges, so whoever changes an
// index that others have open must keep them out, as SQL's table locks do.
#pragma once

#include <slate/config.h>
#include <slate/status.h>

#include "../buffer/buffer_pool_manager.h"
#include "b_plus_tree_page.h"
#include "../recovery/log_manager.h"
#include "../storage/table/table_heap.h"
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>

#include "key_codec.h"

#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace slate {

class BPlusTree;

// Forward range scan over the leaf sibling chain.
class IndexIterator {
 public:
  IndexIterator() = default;

  [[nodiscard]] bool AtEnd() const noexcept { return page_id_ == kInvalidPageId; }
  [[nodiscard]] std::span<const std::byte> key() const noexcept { return key_; }
  [[nodiscard]] const RID& rid() const noexcept { return rid_; }
  [[nodiscard]] const Status& status() const noexcept { return status_; }

  IndexIterator& operator++();

  // Backward traversal, for ORDER BY ... DESC.
  //
  // Separate from operator++ rather than a direction flag: the two differ in
  // how they cross a page boundary (index_ = 0 versus key_count() - 1), and a
  // flag would put a branch in the hot path of the common forward case.
  IndexIterator& operator--();
  [[nodiscard]] bool operator==(const IndexIterator& o) const noexcept {
    return page_id_ == o.page_id_ && index_ == o.index_;
  }
  [[nodiscard]] bool operator!=(const IndexIterator& o) const noexcept { return !(*this == o); }

 private:
  friend class BPlusTree;
  IndexIterator(const BPlusTree* tree, page_id_t page, uint16_t index);
  // At the end because something failed. Compares equal to End(), so a scan has
  // to look at status() once it stops.
  explicit IndexIterator(Status failed) : status_(std::move(failed)) {}
  [[nodiscard]] bool CheckIsLeaf(std::span<const std::byte> page);
  void Materialize();
  // Mirror of Materialize for backward movement across page boundaries.
  void MaterializeBackward();

  const BPlusTree* tree_ = nullptr;
  // Sentinel for "the last entry of this page", used when stepping backwards
  // across a boundary before the predecessor's size is known.
  static constexpr uint16_t kBeforeFirst = 0xFFFF;

  page_id_t page_id_ = kInvalidPageId;
  uint16_t index_ = 0;
  EncodedKey key_;
  RID rid_{};
  Status status_;
};

class BPlusTree {
 public:
  //
  // Pass `log` whenever the tree must survive a crash, rather than attaching it
  // afterwards with set_log: only then is the empty root page itself logged.
  // Without that record, redo replays the first inserts onto a page that was
  // never laid out as a leaf, fails, and the database cannot be opened.
  static Result<BPlusTree> Create(BufferPoolManager* pool, KeySchema key_schema,
                                  LogManager* log = nullptr);
  static BPlusTree Open(BufferPoolManager* pool, page_id_t root_page_id, KeySchema key_schema);

  // Written out because std::atomic is not movable. Relaxed throughout: a tree
  // being moved is not concurrently in use.
  BPlusTree(BPlusTree&& other) noexcept
      : structure_(std::move(other.structure_)),
        log_(other.log_),
        txn_(other.txn_),
        pool_(other.pool_),
        root_page_id_(other.root_page_id_),
        key_schema_(std::move(other.key_schema_)),
        rightmost_split_(other.rightmost_split_) {}
  BPlusTree& operator=(BPlusTree&&) noexcept = default;
  BPlusTree(const BPlusTree&) = delete;

  // kConstraintViolation if the key is already present.
  Status Insert(std::span<const std::byte> key, RID rid);
  [[nodiscard]] Result<RID> Lookup(std::span<const std::byte> key) const;
  Status Remove(std::span<const std::byte> key);

  [[nodiscard]] IndexIterator Begin() const;
  // First entry with key >= `key`. The basis of every range scan.
  [[nodiscard]] IndexIterator Seek(std::span<const std::byte> key) const;

  // The LAST entry, for a reverse walk. Symmetric with Begin().
  [[nodiscard]] IndexIterator Last() const;

  // The last entry at or before `key`, which is where a descending range scan
  // starts. Symmetric with Seek(), which finds the first entry at or after.
  [[nodiscard]] IndexIterator SeekLast(std::span<const std::byte> key) const;
  [[nodiscard]] IndexIterator End() const { return IndexIterator{}; }

  // Split policy for a full leaf. Exposed only so the benchmark can measure the
  // counterfactual: with the rightmost heuristic off, ascending inserts leave
  // every leaf permanently ~50% full. Production always wants it on.
  void set_rightmost_split_heuristic(bool enabled) noexcept { rightmost_split_ = enabled; }

  // Attach the log so index changes are recoverable. Not owned; must outlive
  // the tree. Without it the tree still works, but a crash leaves the heap
  // recovered and the index not -- which is silent wrong answers on every
  // subsequent index scan, not merely a lost index.
  void set_log(LogManager* log) noexcept { log_ = log; }
  void set_txn(TxnContext* txn) noexcept { txn_ = txn; }

  // Fixed when the index is created, and so its identity: the catalog and the log
  // both refer to an index by this page. Splitting and merging change what is on
  // the page, never which page it is.
  [[nodiscard]] page_id_t root_page_id() const noexcept {
    return root_page_id_;
  }
  [[nodiscard]] const KeySchema& key_schema() const noexcept { return key_schema_; }
  [[nodiscard]] BufferPoolManager* pool() const noexcept { return pool_; }

  // Full structural check. Verifies, over the whole tree:
  //   1. every leaf is at the same depth
  //   2. keys are sorted within every node
  //   3. every key in child[i] lies in [separator[i], separator[i+1])
  //   4. the leaf sibling chain visits every leaf exactly once, in key order
  //   5. no node except the root is underfull
  // Replays one kIndexInsert / kIndexDelete record onto a leaf page.
  //
  // Free-standing: recovery has no tree to call into, only bytes. Registered
  // with RecoveryManager::set_index_redo, which is how layer 2 replays a layer
  // 3 structure without depending on it.
  static Status RedoIndexRecord(const LogRecord& record, std::span<std::byte> page_bytes);

  [[nodiscard]] Status Validate() const;

  [[nodiscard]] Result<uint32_t> Height() const;
  [[nodiscard]] Result<uint64_t> CountEntries() const;
  [[nodiscard]] Result<uint32_t> CountPages() const;
  // Every page the index occupies, root included.
  [[nodiscard]] Result<std::vector<page_id_t>> PageIds() const;
  // Mean fraction of usable bytes in use across leaves: the density figure that
  // the 90/10 split rule exists to improve.
  [[nodiscard]] Result<double> LeafFillFactor() const;

 private:
  friend class IndexIterator;
  BPlusTree(BufferPoolManager* pool, page_id_t root, KeySchema ks)
      : pool_(pool), root_page_id_(root), key_schema_(std::move(ks)) {}

  // Appends `record`, stamps the resulting LSN into `page_bytes` and re-seals.
  // Call with the page's write latch still held.
  Status LogAndStamp(LogRecord record, std::span<std::byte> page_bytes, page_id_t page_id);

  // A split or merge in progress; see the .cpp.
  class StructureChange;

  // The leaf that owns `key`, read-latched.
  Result<ReadPageGuard> FindLeaf(std::span<const std::byte> key) const;

  // Serializes writers across the whole tree.
  //
  // STEP ONE of three, and deliberately the coarse one. The correct fine-
  // grained scheme is latch crabbing -- hold the parent's latch until the child
  // is proven safe -- then optimistic descent, then B-link. Each is a real
  // improvement and each is a place to get concurrency subtly wrong.
  //
  // This is correct now and measurable now: readers still run fully
  // concurrently (they take page latches only), and the concurrent-insert
  // benchmark gives crabbing something to beat. Shipping a coarse lock you can
  // measure beats shipping a fine one you cannot yet trust.
  //
  // Serializes STRUCTURE-MODIFYING writers only.
  //
  // Step two of three. Step one held this across every insert and remove, which
  // was correct and fully serialized writers. Most writes do not restructure
  // anything -- an insert splits roughly once per (fanout/2) inserts -- so the
  // common path now takes only the leaf's own write latch and never touches
  // this at all.
  //
  //   optimistic: read-latch down, write-latch the leaf, mutate, done
  //   pessimistic: if the leaf would split, drop everything, take this lock,
  //                re-descend and restructure under it
  //
  // Restarting rather than upgrading is deliberate: std::shared_mutex has no
  // atomic upgrade, so an upgrade means release-then-reacquire, after which the
  // page may have changed anyway -- which is exactly the descent/mutation gap
  // that made step one necessary.
  //
  // Held by pointer so BPlusTree stays movable: a mutex member is not, and
  // Create() returns Result<BPlusTree> by value.
  struct Structure {
    std::recursive_mutex latch;
    // Splits and merges so far. Counted while all their pages are latched and
    // none has changed yet, so a descent during which this stayed the same has
    // arrived at the right leaf. One that finds it different starts again: keys
    // may have moved to either side, or the leaf may no longer be in the tree.
    std::atomic<uint64_t> changes{0};
  };
  std::unique_ptr<Structure> structure_ = std::make_unique<Structure>();
  // How often a descent starts again before it holds structure changes off.
  static constexpr int kDescents = 4;

  LogManager* log_ = nullptr;
  TxnContext* txn_ = nullptr;

  struct PathEntry {
    page_id_t page_id;
    uint16_t child_index;
  };

  // Where a descent for some key goes from an internal node.
  struct Step {
    page_id_t child = kInvalidPageId;
    uint16_t child_index = 0;
    uint16_t level = 0;   // of the node, not of the child
  };
  // One level down from `page`, or nothing if it is a leaf. Then `leaf`, unless
  // null, receives the page, read-latched.
  Result<std::optional<Step>> StepDown(page_id_t page, std::span<const std::byte> key,
                                       ReadPageGuard* leaf) const;

  Status DescendToLeaf(std::span<const std::byte> key, std::vector<PathEntry>* path,
                       page_id_t* leaf_out) const;
  Result<page_id_t> LeftmostLeaf() const;

  Status SplitLeafAndInsert(page_id_t leaf_id, std::span<const std::byte> key, RID rid,
                            std::vector<PathEntry>* path);
  Status InsertIntoParent(StructureChange* change, std::vector<PathEntry>* path,
                          const EncodedKey& separator, page_id_t right_child);
  Status Rebalance(StructureChange* change, std::vector<PathEntry>* path, page_id_t node_id);
  Status ValidateSubtree(page_id_t page_id, std::span<const std::byte> lower_bound,
                         bool has_lower, std::span<const std::byte> upper_bound, bool has_upper,
                         uint16_t expected_level, bool is_root, uint32_t* leaf_depth,
                         uint32_t depth) const;

  BufferPoolManager* pool_ = nullptr;
  // Written once, by Create().
  page_id_t root_page_id_ = kInvalidPageId;
  KeySchema key_schema_;
  bool rightmost_split_ = true;
};

}  // namespace slate
