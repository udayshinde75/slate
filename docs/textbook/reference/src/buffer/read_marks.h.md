# `src/buffer/read_marks.h`

**Why it exists.** The root of an index is read by every thread for every lookup. Pinning and latching it means *writing* to its frame, and the memory unit with the counter then travels between the cores with every read. Reading 8 KiB is cheap; quarrelling about a counter is not.

Here each thread has a place of its own, where it writes which frame it is reading. A reader writes only to its own memory. The work moves to those who want to *change* the page: they must look through all marks. That is right for pages read a million times for each change.

The technique is known as *hazard pointers* (Michael, 2004), used there for freeing memory in lock-free structures.

### `ReadMarks`

<!--facts-->**Where** [read_marks.h:15–25](../../../../../src/buffer/read_marks.h#L15)<!--/facts-->

Only static functions; the marks are global, so all pools of the process share them. A mark's type is an atomic pointer to a frame.

| Function | Defined | What it does |
|---|---|---|
| `ReadMarks::Mine` | [read_marks.h:21](../../../../../src/buffer/read_marks.h#L21) | Declared here. |

## Tests

`UnpinnedReadTest.*` in `buffer_pool_test.cpp`.
