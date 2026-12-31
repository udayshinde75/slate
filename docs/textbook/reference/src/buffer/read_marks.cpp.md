# `src/buffer/read_marks.cpp`

**Why it exists.** Hands out the marks of [`read_marks.h`](read_marks.h.md) and searches them. 256 marks of 128 bytes, 32 KiB in all, `constinit`: they are ready before any code runs, so there is no question about the order of initialisation.

### `OwnedMark`

<!--facts-->**Where** [read_marks.cpp:10–13](../../../../../src/buffer/read_marks.cpp#L10)<!--/facts-->

One mark and whether a thread owns it. 128 bytes each, so that no two threads write into the same unit.

### `Owner`

<!--facts-->**Where** [read_marks.cpp:24–46](../../../../../src/buffer/read_marks.cpp#L24)<!--/facts-->

A `thread_local` object: takes a free mark in its constructor, returns it in its destructor, that is, when the thread ends. Next to it stands the plain pointer `my_mark`, which can still be read when the object is already gone.

`marks_used` remembers up to where marks were ever taken, so that a search over a few threads looks at a few marks.

### `ReadMarks::Mine`

<!--facts-->**Where** [read_marks.cpp:50–56](../../../../../src/buffer/read_marks.cpp#L50) · **Called by** `BufferPoolManager::TryReadUnpinned` · **Runs in the tests** 1,422,497<!--/facts-->

The thread's mark, or null for the 257th thread that lives at the same time; it then reads the ordinary way. A thread that once got none does not ask again.

### `ReadMarks::WaitUntilUnread`

<!--facts-->**Where** [read_marks.cpp:58–63](../../../../../src/buffer/read_marks.cpp#L58) · **Called by** `Frame::StopUnpinnedReads` · **Runs in the tests** 10,703<!--/facts-->

Goes through all used marks and waits at each until it no longer names the frame, giving way to other threads in between. Correct only if new readers have been ruled out before.

| Function | Defined | What it does |
|---|---|---|
| `Owner::Owner` | [read_marks.cpp:27–41](../../../../../src/buffer/read_marks.cpp#L27) | Looks for a free mark: first a look, then an atomic exchange. |
| `Owner::~Owner` | [read_marks.cpp:42–45](../../../../../src/buffer/read_marks.cpp#L42) | Gives it back. |
