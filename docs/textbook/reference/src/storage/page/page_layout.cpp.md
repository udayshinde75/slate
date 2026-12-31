# `src/storage/page/page_layout.cpp`

**Why it exists.** Reading, writing and verifying the common header of [`page_layout.h`](page_layout.h.md).

### `VerifyPage`

<!--facts-->**Where** [page_layout.cpp:66–91](../../../../../../src/storage/page/page_layout.cpp#L66) · **Called by** `CmdFreeList`, `CmdPages`, `CmdVerify`, `DiskManager::AllocatePage`, `DiskManager::CountFreeList`, `DiskManager::DeallocatePage`, `DiskManager::LoadExisting`, `DiskManager::ReadPage`, `ReadBestHeader` · **Calls** `ComputePageChecksum`, `IsValidPageType`, `LoadU16`, `LoadU32`, `Status::Corruption` · **Runs in the tests** 56,242<!--/facts-->

In this order: checksum (changed bits, torn write), page number (written to the wrong place), known type. Each has its own message, since each points to a different cause. An all-zero page is refused, because the CRC of zeros is not zero: Slate's CRC32C starts from all ones.

It is `noexcept` and yet builds strings for the message. If memory ran out there, the process would end (R-30).

### `SealPage`

<!--facts-->**Where** [page_layout.cpp:60–64](../../../../../../src/storage/page/page_layout.cpp#L60) · **Called by** `BPlusTree::LogAndStamp`, `DatabaseHeader::EncodeToPage`, `DiskManager::WritePage`, `InitCommon`, `InitializePage`, `RecoveryManager::Redo`, `RecoveryManager::Undo`, `SlottedPage::Initialize`, `StructureChange::Install` and 3 more · **Calls** `ComputePageChecksum`, `StoreU32` · **Runs in the tests** 995,630<!--/facts-->

Writes the page's number, then the checksum over it; the order matters. Called before every write to disk. The heap also calls it after every *change* in memory, where nobody checks it. That costs a checksum over 8 KiB per inserted row and could be dropped: [chapter 16](../../../../16_performance_engineering.md) measures it.

| Function | Defined | What it does |
|---|---|---|
| `PageTypeName` | [page_layout.cpp:11–24](../../../../../../src/storage/page/page_layout.cpp#L11) | A type as text. |
| `IsValidPageType` | [page_layout.cpp:26–28](../../../../../../src/storage/page/page_layout.cpp#L26) | Is the number a known type? |
| `PageHeader::Decode` | [page_layout.cpp:30–41](../../../../../../src/storage/page/page_layout.cpp#L30) | Reads the header. |
| `PageHeader::Encode` | [page_layout.cpp:43–52](../../../../../../src/storage/page/page_layout.cpp#L43) | Writes it, checksum included as it stands. |
| `ComputePageChecksum` | [page_layout.cpp:54–58](../../../../../../src/storage/page/page_layout.cpp#L54) | CRC32C over everything but itself. |
| `InitializePage` | [page_layout.cpp:93–101](../../../../../../src/storage/page/page_layout.cpp#L93) | Zeros, a header without LSN, sealed. |
