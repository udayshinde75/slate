# `tools/slate-dump/main.cpp`

**Why it exists.** Looks into a database file that is suspect, *without changing it*. So it does not use `DiskManager::Open`, which marks the file as open. (By R-31 that can even destroy a file that is not a database.)

| Command | |
|---|---|
| none | Both header slots, uuid, format, page count, clean or not |
| `--page N` | Header and bytes of a page |
| `--pages` | One line per page |
| `--freelist` | Follows the free list, detects cycles |
| `--verify` | Checks every page; exit code 2 if one is bad |

**Not shown:** rows, index entries, the log. A command that prints log records with `LogRecord::ToString` would be the most useful addition; [chapter 14](../../../14_crash_recovery_and_aries.md) uses such a trace.

**Beware of a database in use:** pages may be read half-written and reported as bad.

### `Reader`

<!--facts-->**Where** [main.cpp:72–96](../../../../../tools/slate-dump/main.cpp#L72)<!--/facts-->

A file opened for reading and its size in pages.

### `ReadBestHeader`

<!--facts-->**Where** [main.cpp:100–129](../../../../../tools/slate-dump/main.cpp#L100), [main.cpp:100–129](../../../../../tools/slate-dump/main.cpp#L100) · **Called by** `CmdFreeList`, `CmdSummary` · **Calls** `DatabaseHeader::DecodeFromPage`, `Reader::Read`, `Status::Corruption`, `VerifyPage`<!--/facts-->

Chooses the header slot with the highest valid generation, as `DiskManager` does, but reports on both.

### `CmdFreeList`

<!--facts-->**Where** [main.cpp:222–247](../../../../../tools/slate-dump/main.cpp#L222), [main.cpp:222–247](../../../../../tools/slate-dump/main.cpp#L222) · **Called by** `Main` · **Calls** `Fail`, `LoadU32`, `PageHeader::Decode`, `PageTypeName`, `ReadBestHeader`, `Reader::Read`, `Reader::page_capacity`, `VerifyPage`<!--/facts-->

Follows the chain with a counter as a limit, so a circle in a damaged file does not become an endless loop.

| Function | Defined | What it does |
|---|---|---|
| `Fail` | [main.cpp:30–33](../../../../../tools/slate-dump/main.cpp#L30) | Prints an error, returns 1. |
| `PrintUsage` | [main.cpp:35–46](../../../../../tools/slate-dump/main.cpp#L35) | Usage. |
| `Uuid`, `Timestamp` | [main.cpp:48–57](../../../../../tools/slate-dump/main.cpp#L48), [main.cpp:59–70](../../../../../tools/slate-dump/main.cpp#L59) | Formatting. The branch for `_WIN32` is a remnant; Windows is not supported. |
| `Reader::Open`, `Reader::Read` | [main.cpp:74–82](../../../../../tools/slate-dump/main.cpp#L74), [main.cpp:84–87](../../../../../tools/slate-dump/main.cpp#L84) | Open; read one page. |
| `Reader::page_capacity`, `Reader::file_size` | [main.cpp:89](../../../../../tools/slate-dump/main.cpp#L89), [main.cpp:90](../../../../../tools/slate-dump/main.cpp#L90) | Sizes. |
| `HexDump` | [main.cpp:131–149](../../../../../tools/slate-dump/main.cpp#L131) | 16 bytes per line, with characters. |
| `CmdSummary`, `CmdPage`, `CmdPages`, `CmdVerify` | [main.cpp:151–176](../../../../../tools/slate-dump/main.cpp#L151), [main.cpp:178–204](../../../../../tools/slate-dump/main.cpp#L178), [main.cpp:206–220](../../../../../tools/slate-dump/main.cpp#L206), [main.cpp:249–262](../../../../../tools/slate-dump/main.cpp#L249) | The commands. |
| `Main`, `main` | [main.cpp:264–283](../../../../../tools/slate-dump/main.cpp#L264), [main.cpp:288](../../../../../tools/slate-dump/main.cpp#L288) | Chooses the command. `--page abc` ends with an uncaught exception from `std::stoul`. |

## Tests

None.
