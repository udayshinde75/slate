# `src/buffer/replacer/lru_replacer.cpp`

**Why it exists.** The list operations of [`lru_replacer.h`](lru_replacer.h.md). All O(1).

| Function | Defined | What it does |
|---|---|---|
| `LruReplacer::LruReplacer` | [lru_replacer.cpp:7](../../../../../../src/buffer/replacer/lru_replacer.cpp#L7) | One node per frame. |
| `LruReplacer::Unlink` | [lru_replacer.cpp:9–17](../../../../../../src/buffer/replacer/lru_replacer.cpp#L9) | Takes a frame out; nothing if it is not in. |
| `LruReplacer::PushFront` | [lru_replacer.cpp:19–29](../../../../../../src/buffer/replacer/lru_replacer.cpp#L19) | Puts it in front; nothing if it is in already. |
| `LruReplacer::RecordAccess` | [lru_replacer.cpp:31–40](../../../../../../src/buffer/replacer/lru_replacer.cpp#L31) | If a candidate, to the front. A pinned frame gets its place when it is released, so "recent" means "recently *released*". Ignores the kind of access. |
| `LruReplacer::SetEvictable` | [lru_replacer.cpp:42–50](../../../../../../src/buffer/replacer/lru_replacer.cpp#L42) | In or out. |
| `LruReplacer::Evict` | [lru_replacer.cpp:52–58](../../../../../../src/buffer/replacer/lru_replacer.cpp#L52) | Takes the last. |
| `LruReplacer::Remove` | [lru_replacer.cpp:60–64](../../../../../../src/buffer/replacer/lru_replacer.cpp#L60) | Takes the frame out. |
