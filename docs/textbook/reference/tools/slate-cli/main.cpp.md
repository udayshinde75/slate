# `tools/slate-cli/main.cpp`

**Why it exists.** An interactive command line. Also the way all scripts in `scripts/checks/` drive the engine. **Depends on** the public API only, and on `row.Own` and the names of types from `common`.

```bash
build/release/tools/slate-cli shop.db
```

### `Main`

<!--facts-->**Where** [main.cpp:179–246](../../../../../tools/slate-cli/main.cpp#L179), [main.cpp:179–246](../../../../../tools/slate-cli/main.cpp#L179) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `CmdFreeList`, `CmdPage`, `CmdPages`, `CmdSummary`, `CmdVerify`, `Connection::Execute`, `Database::Close`, `Database::Connect`, `Database::Open` and 21 more<!--/facts-->

1. `--version` and usage.
2. Open the database, make a connection.
3. Read lines. A line that begins with `.`, with nothing pending, is a command. Everything else is collected until a semicolon outside quotes and comments ends a statement.
4. Run each statement; print the table or the error.
5. At the end, close, and report an error in closing.

**Exit code.** 0 even if statements failed. A script must search the output for `Error`. A switch such as `--stop-on-error` would help.

**Without a terminal** the prompt is printed all the same, so the output of scripts begins with `slate> `, and the check scripts remove it.

### `TakeStatement`

<!--facts-->**Where** [main.cpp:78–100](../../../../../tools/slate-cli/main.cpp#L78), [main.cpp:78–100](../../../../../tools/slate-cli/main.cpp#L78) · **Called by** `Main`<!--/facts-->

Takes the first complete statement from the text so far. It knows quotes and comments a second time, beside the lexer. It begins again at the start of the text with each line, so a statement of n lines costs O(n²): 100,000 lines of one `INSERT` become slow.

### `PrintResult`

<!--facts-->**Where** [main.cpp:20–63](../../../../../tools/slate-cli/main.cpp#L20), [main.cpp:20–63](../../../../../tools/slate-cli/main.cpp#L20) · **Called by** `Main`, `RunDotCommand` · **Calls** `PrintResult::operator()`, `Value::IsNull`, `Value::ToString`<!--/facts-->

An aligned table. Measures all rows, so the whole result is kept in memory; the API returns it whole in any case. **Limit:** widths are counted in bytes, so columns with `é` are shifted.

### `RunDotCommand`

<!--facts-->**Where** [main.cpp:118–177](../../../../../tools/slate-cli/main.cpp#L118), [main.cpp:118–177](../../../../../tools/slate-cli/main.cpp#L118) · **Called by** `Main` · **Calls** `Connection::Execute`, `Connection::Explain`, `PrintHelp`, `PrintResult`, `Row::Own`, `Status::InvalidArgument`, `Status::NotFound`, `TypeText`, `Value::AsBoolean` and 5 more<!--/facts-->

`.help`, `.tables`, `.schema`, `.explain`. `.tables` and `.schema` are ordinary queries on the system tables, with the name as a *parameter* and not pasted into the text.

| Function | Defined | What it does |
|---|---|---|
| `PrintHelp` | [main.cpp:65–73](../../../../../tools/slate-cli/main.cpp#L65) | The help text. |
| `IsBlank` | [main.cpp:103–116](../../../../../tools/slate-cli/main.cpp#L103) | Only white space, semicolons and comments. |
| `main` | [main.cpp:251](../../../../../tools/slate-cli/main.cpp#L251) | Calls `Main`. |

## Tests

`slate_cli_version` in `tests/CMakeLists.txt` checks the version only. In practice the scripts test much of the rest.
