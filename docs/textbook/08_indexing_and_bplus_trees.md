# 8. Indexing and B+ trees

Finding a row without reading the table. **Files:** `src/index/`. **Before this:** [the buffer pool](07_buffer_pool.md).

## 8.1 The problem

A table of a hundred million rows has about a million pages. `WHERE id = 48113` without help reads them all: 100 seconds at 100 µs each. With an index: four pages.

**Intuition.** The index of a book. It is sorted, so you find a word by opening it in the middle and going left or right; and it holds *page numbers*, not the text itself.

## 8.2 From the binary tree to the B+ tree

A balanced binary tree finds one of 100 million keys in 27 steps. In memory, excellent. On a disk each step is an access: 27 × 100 µs.

**The idea.** A page is read as a whole anyway. So put not one key in a node, but as many as fit in 8 KiB. With 626 children per node:

| Levels | Keys at most (integers) |
|---|---|
| 1 | 542 |
| 2 | 339,000 |
| 3 | 212 million |
| 4 | 133 billion |

> height ≈ log_f(n), with *f* = children per node

The base of the logarithm is everything. Three levels, of which the upper two are always in memory, make *one* disk access.

**B tree or B+ tree?**

| | B tree | B+ tree |
|---|---|---|
| Row addresses | in all nodes | only in the leaves |
| Inner nodes | hold less, so the tree is higher | only keys: wide |
| Range scan | up and down through the tree | from leaf to leaf |

Slate, like nearly every database, uses the B+ tree.

**Rules (invariants).**
1. All leaves are at the same depth.
2. Keys in a node are sorted.
3. In an inner node, everything in child *i* is ≥ key *i* and < key *i*+1.
4. Leaves form a chain in key order, in both directions.
5. Each node except the root is at least half full. *(In Slate only approximately; see 8.7.)*

## 8.3 A node in Slate

```text
0        24        48                                             8192
| header | level,  | slot 0 | slot 1 | …  →   free   ←  … key 1 | key 0 |
|        | chain   |  sorted by key                in order of arrival  |
```

As in [slotted pages](06_storage_engine.md), a directory at the front and the bytes at the back. A leaf slot has 10 bytes: position and length of the key, and the RID. An inner slot has 8: position, length, child.

**Why slots?** To insert in the middle, only slots of a few bytes move. The keys stay where they are.

**Worked numbers.** An integer key has 5 bytes. Leaf: (8,192 − 48) / 15 = 542 entries. Inner: 8,144 / 13 = 626 children.

## 8.4 Keys as bytes

An index may cover several columns with different types. Comparing them by type means a branch per column in the most frequent operation there is. Slate translates each key once, into bytes whose order *as bytes* is the wanted order. After that the tree knows only `memcmp`.

> sign(memcmp(E(a), E(b))) = sign(compare(a, b))

These are real outputs of [`EncodeKey`](../../src/index/key_codec.cpp#L79):

| Value | Bytes | Reason |
|---|---|---|
| `INTEGER` −2 | `01 7F FF FF FE` | sign bit flipped, highest byte first |
| −1 | `01 7F FF FF FF` | |
| 0 | `01 80 00 00 00` | |
| 1 | `01 80 00 00 01` | |
| 258 | `01 80 00 01 02` | |
| `NULL` | `00` | the first byte says: null or not |
| `DOUBLE` −2.0 | `01 3F FF FF FF FF FF FF FF` | negative: all bits flipped |
| −1.0 | `01 40 0F FF FF FF FF FF FF` | |
| 0.0 | `01 80 00 00 00 00 00 00 00` | positive: only the sign flipped |
| 1.0 | `01 BF F0 00 00 00 00 00 00` | |
| `'a'` | `01 61 00 00` | end mark `00 00` |
| `'ab'` | `01 61 62 00 00` | |
| `'a\0b'` | `01 61 00 FF 62 00 00` | a zero inside becomes `00 FF` |
| 1 `DESC` | `FE 7F FF FF FE` | everything inverted |
| 2 `DESC` | `FE 7F FF FF FD` | smaller than the line above |

**Why the highest byte first?** `memcmp` begins at the front. In memory, a little-endian machine has 258 as `02 01 00 00` and 1 as `01 00 00 00`; compared that way it happens to work, but 256 = `00 01 00 00` would come before 1.

**Why flip the sign?** In two's complement, −1 is `FFFFFFFF` and would come after every positive number.

**Why the end mark for text?** Consider an index on (first, last) with `('a', 'bc')` and `('ab', 'c')`. Simply joined, both are `abc`. With the mark: `a 00 00 b c …` against `a b 00 00 c …`. They differ, and the shorter comes first, as it should.

**Non-unique indexes.** Two rows with the same key would be the same entry. So the RID is appended to the key, which makes every entry unique. Equal keys are then sorted by RID, and all entries for a value form a *range*.

## 8.5 Looking up

From the root: binary search for the child, go down, repeat; in the leaf, binary search for the key. [`BPlusTree::Lookup`](../../src/index/b_plus_tree.cpp#L299).

**Complexity.** O(log₂ n) comparisons in all, O(log_f n) pages.

**Trace.** With texts of 2,000 bytes, four entries fill a leaf, so the trees stay small enough to draw. Tree with A C | F H K | M P T Z:

| Step | Page | Comparison | Next |
|---|---|---|---|
| 1 | p2, inner: `p3 <F> p5 <M> p4` | H ≥ F, H < M | p5 |
| 2 | p5, leaf: F H K | binary search | found at 1 |

## 8.6 Inserting

Find the leaf; if there is room, insert a slot. If not, *split*.

**Trace, real output.** `used` counts the bytes in a leaf of 8,144.

| Insert | Tree afterwards | What happened |
|---|---|---|
| M | `[M]` | root is a leaf |
| F | `[F M]` | |
| T | `[F M T]` | |
| A | `[A F M T]` | used 8,052: full |
| **P** | `[A F] <M> [M P T]` | **split of the root** |
| Z | `[A F] <M> [M P T Z]` | |
| C | `[A C F] <M> [M P T Z]` | |
| H | `[A C F H] <M> [M P T Z]` | |
| **K** | `[A C] <F> [F H K] <M> [M P T Z]` | leaf split, F goes to the parent |

Look at P. Five entries, A F M P T, are divided 2 and 3. The first key of the right half, M, becomes the signpost in a new root. The tree has *grown at the top*. That is why all leaves are always at the same depth: a B+ tree never grows downwards.

**A leaf copies its key up, an inner node pushes it up.** M stands in the root *and* in the leaf, since the leaf holds the address of the row. When an inner node splits, the middle key only moves: there it is nothing but a signpost.

**The root keeps its page number.** In an ordinary textbook the new root is a new page. Here the old content goes to *two* new pages, and page 2 stays the root. So the catalog never has to be corrected.

### Splitting off-centre

Insert A, B, C, … in order. With a split in the middle, each left half is never touched again and stays half empty. Slate notices that the insert is at the far right, and splits at 90 percent ([`ChooseLeafSplit`](../../src/index/b_plus_tree.cpp#L22)):

`[A B C D] <E> [E]`, then … `<E> [E F G H] <I> [I]`

Every leaf left behind is full. Measured with 300,000 ascending keys: 782 leaves at 90 percent, against 1,407 at 50.

## 8.7 Removing

Take out the slot. If the node is then less than half full, *merge* it with a neighbour, or take some entries from it.

**Trace.** From `[A B C D] <E> [E F G H] <I> [I J]`:

| Remove | Afterwards | What happened |
|---|---|---|
| J | `[A B C D] <E> [E F] <G> [G H I]` | too empty; both together do not fit in one: **shared out**, and the signpost is now G |
| I | `[A B C D] <E> [E F G H]` | both fit in one: **merged**, the right page is freed |
| H | `[A B C D] <E> [E F G]` | used 8,042: only the slot is gone |

The last line deserves a second look. After removing H there are three entries of 2,013 bytes, 6,039 in all. The program says 8,042. *The key's 2,003 bytes are still counted.*

### Where Slate is wrong here

Go on, from another tree. Real output again:

| Remove | Left leaf | used |
|---|---|---|
| A | `F H K` | 8,042 |
| F | `H K` | 8,032 |
| H | `K` | 8,022 |
| K | *(empty)* | **8,012** |

An empty leaf that counts as full. It is never merged and never collected. Two defects follow, both confirmed.

**R-1.** Now insert something into this leaf. No room: 8,012 used. So it must be split. A split needs two entries, and with the new one there is only one. `SLATE_CHECK(n >= 2)` ends the program. Insert and delete one row about 1,600 times and you are there.

**R-2.** `ORDER BY k DESC` begins at the last leaf. If that is the empty one, [`BPlusTree::Last`](../../src/index/b_plus_tree.cpp#L742) says that the index has no entries. Rows are silently missing.

**The repair** for both: when an entry does not fit, first see whether it *would* after cleaning up. `ExtractAll` and `LoadAll` exist already. And count only live bytes in `UsedBytes`.

**How could 25 tests of the tree miss it?** The random tests scatter keys widely, so a leaf seldom sees many removals between two splits. And `Validate` computes "too empty" with the same function as the tree. *A checker that shares the code's idea of what is right cannot find a mistake in that idea.*

## 8.8 Several threads

**The classical way** is *latch coupling*: latch the child before releasing the parent. Correct; but every lookup latches the root, and its memory then travels between all cores.

**Slate's way,** in three parts:

1. **Lookups latch only the leaf.** On the way down each inner node is read without pin and latch ([chapter 7](07_buffer_pool.md)), and released before the next is looked at.
2. **One split or merge at a time** per tree, under a mutex, working on *copies* of the pages ([`StructureChange`](../../src/index/b_plus_tree.cpp#L120)).
3. **A counter, `changes`.** A lookup notes it before the descent and compares after latching the leaf. Different: the way may have led to the wrong leaf, start again.

```mermaid
sequenceDiagram
  participant R as Lookup of K
  participant W as Insert that splits
  R->>R: note changes = 7
  R->>R: root says: page 5
  W->>W: latch root, 5, new page 9
  W->>W: changes = 8
  W->>W: install: K moves to page 9
  W->>W: release
  R->>R: latch page 5, changes is 8
  R->>R: start again: root says page 9
```

Without the counter, R would search in page 5, not find K, and report "not found" for a key that has been there all the time. The history notes tell that exactly this happened: a test, written to fail first, said "1 of 2000 successfully inserted keys cannot be found".

**Why is the counter raised *before* the pages are changed?** So that a reader who still sees 7 after latching the leaf knows: the change has not begun, since it would need my latch.

**The alternative, a B-link tree** (Lehman and Yao, 1981): each node also knows its right neighbour and its greatest key. Whoever arrives too far left just goes right. No counter, no starting again, several splits at once. The fields are reserved in Slate's node header, and unused.

**What it brings, measured** (Apple M2, 4 fast and 4 slow cores, three runs):

| Threads | Lookups | Inserts |
|---|---|---|
| 1 | 2.2–2.3 M/s | 1.8–2.2 M/s |
| 2 | 1.5–1.6 × | 0.8–1.0 × |
| 4 | 2.0–2.3 × | 1.4–1.7 × |
| 8 | 1.5–1.7 × | 1.4–1.8 × |

That is modest. Two threads inserting are no faster than one. Such figures belong in an honest answer about "concurrent B+ trees".

## 8.9 Crash safety

A split changes three pages or more. A crash between them would leave a tree in which some keys cannot be reached.

Slate writes **one log record with the complete new images of all pages concerned**, before any page is changed. Redo puts them all back; or the record is not on the disk, and none was changed there, since a page may not be written before its log record.

**A split is never undone.** If transaction 5 causes a split and is rolled back, its *key* disappears, but the split stays. Meanwhile others may have put their keys in the new page. A split changes the shape, not the contents, so nobody can tell. In the literature such a thing is a *nested top action*.

**So undo works by key, not by page:** "remove key K from tree 2", since K may have moved to another page.

**The price** is space: some 32 KiB of log for each leaf split.

## 8.10 Range scans

Find the first leaf, then follow the chain. The iterator copies each leaf and holds no latch between two calls.

> In SQL, however, ranges use an index only after an equality on an earlier column. The planner always finds the full scan cheaper (R-21, [chapter 11](11_query_optimisation.md)).

## 8.11 Alternatives

| Structure | Better at | Worse at |
|---|---|---|
| Hash index | equality, O(1) | no ranges, no order |
| LSM tree (RocksDB) | writing: only ever appends | reading: several places to look |
| Bitmap index | columns with few values, analysis | changes |
| Skip list | concurrency in memory | on disk |
| Sorted array | reading, size | inserting O(n) |

The design document compares B+ tree with LSM and chooses the B+ tree for its reading and because it is the classical structure.

## 8.12 Common mistakes

1. *"The height is log₂ n."* The base is the fan-out.
2. *"Splitting makes the tree unbalanced for a while."* It grows at the root; it is balanced at every moment.
3. *"The signpost must exist in a leaf."* No: after removing M, `<M>` may stay. It only divides.
4. *"An index always helps."* Not for a tiny table, nor for a condition that half the rows fulfil.
5. *"Undo of an insert restores the page."* Not if somebody else has written there since.

## 8.13 Exercises

1. Draw the tree for 10, 20, 30, 40, 50, 25 with at most three keys per leaf. Check it with your own code.
2. Repeat R-1: how many cycles until the end for a key of *k* bytes? *(Each cycle leaves *k* bytes: about 8,144 / *k*. For 5 bytes, 1,628. Measured: 1,627.)*
3. Write `Last` in O(log n): follow the *last* child, and step back over empty leaves.
4. Write `Validate` so that it finds R-2. What must it count itself?
5. Prefix compression: keys in a leaf often begin alike. How would you store that? What does it do to `memcmp`?
6. Why can two inner nodes not be merged without taking the separator from the parent? *(The right node's first child has no key; the separator is exactly its lower limit.)*

## 8.14 Questions

1. *Why does every entry in a non-unique index contain the RID in its key?* So that removing one of a thousand equal keys finds the right one in O(log n).
2. *How do you delete while others read?* Slate latches the leaf exclusively. Readers are either before or after.
3. *What if the root is being split while I read it?* The unpinned read fails its second look, or `changes` differs; either way it starts again.
4. *How would you build an index on an existing table of a billion rows?* Sort first, then fill leaves from left to right: no splits, full leaves. Slate inserts one by one.
