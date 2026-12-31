# `cmake/tsan.supp`

**Why it exists.** Tells the thread sanitizer to be silent about one report: "possible deadlock" in `BPlusTree::StructureChange`, which latches several pages in varying order.

**Why it is harmless:** only one change of structure per tree runs at a time, and everybody else holds one page latch at most. For a circle, two threads would each have to hold one and want another.

**What it does not silence:** data races. But any *real* deadlock through these functions would now go unreported too.
