# 18. Class and function reference

An index by name: 307 types and 1262 functions, everything in C++ outside `tests/`. For each, where it is defined and which page explains it. The list comes from the compiler's own view of the source, so nothing depends on somebody having remembered it.

**Not listed singly:** types and lambdas inside functions; functions that the compiler generates by itself; overloads appear once. Tests are listed in [their own pages](reference/tests/README.md).

## 18.1 How to use it

You read `FindChildIndex` somewhere and want to know more: search on this page, follow the link to the *class's* page, search there. The page says what it does, what it costs and what can fail; the link on the name leads to the source.

What applies to all functions, unless a page says otherwise, is in [section 17.2](17_file_by_file_reference.md).

## 18.2 The twenty to know by heart

If someone wakes you at night, you should be able to say what these do:

| | Why |
|---|---|
| `Connection::ExecuteLocked` | The course of every statement |
| `Connection::RunStatement` | Which locks, in which order |
| `BufferPoolShard::FetchPage` | The race after releasing the latch |
| `BufferPoolShard::FlushFrameLocked` | Log first |
| `BufferPoolManager::TryReadUnpinned` | Write, then look |
| `LruKReplacer::Evict` | The optimisation with the cold list |
| `SlottedPage::Insert`, `SlottedPage::Compact` | Why addresses are stable |
| `TableHeap::UpdateTuple` | Never more than one hop |
| `BPlusTree::FindLeaf` | The counter `changes` |
| `BPlusTree::SplitLeafAndInsert` | Copy up, push up |
| `StructureChange::Install` | A split as a unit |
| `EncodeKey` | Byte order is value order |
| `LogManager::Append`, `LogManager::FlushLocked` | Group commit |
| `TransactionManager::Commit` | When exactly it is committed |
| `LockManager::Acquire`, `LockManager::BuildWaitsForGraph` | Fairness and its blind spot |
| `RecoveryManager::Redo`, `RecoveryManager::Undo` | ARIES |
| `Engine::Open` | The order of recovery |
| `Parser::ParseExpr` | Pratt |
| `Binder::TryIndexScan` | Which index, and why never for a range |
| `DiskManager::~DiskManager` | The most expensive line in the project |


## 18.3 Types

| Type | Kind | Defined | Described |
|---|---|---|---|
| `(unnamed)` | union | [value.h:188](../../include/slate/value.h#L188) | [page](reference/include/slate/value.h.md) |
| `AbortReason` | enum | [transaction.h:29](../../src/concurrency/transaction.h#L29) | [page](reference/src/concurrency/transaction.h.md) |
| `AccessType` | enum | [replacer.h:31](../../src/buffer/replacer/replacer.h#L31) | [page](reference/src/buffer/replacer/replacer.h.md) |
| `AggregateExecutor` | class | [executor.cpp:983](../../src/execution/executor.cpp#L983) | [page](reference/src/execution/executor.cpp.md) |
| `AggregateExecutor::Accumulator` | struct | [executor.cpp:1093](../../src/execution/executor.cpp#L1093) | [page](reference/src/execution/executor.cpp.md) |
| `AggregateExecutor::Group` | struct | [executor.cpp:1097](../../src/execution/executor.cpp#L1097) | [page](reference/src/execution/executor.cpp.md) |
| `AggregateKind` | enum | [bound_expression.h:103](../../src/planner/bound_expression.h#L103) | [page](reference/src/planner/bound_expression.h.md) |
| `AggregateState` | struct | [aggregate_state.h:26](../../src/execution/aggregate_state.h#L26) | [page](reference/src/execution/aggregate_state.h.md) |
| `AlignedSlab` | class | [buffer_pool_manager.h:58](../../src/buffer/buffer_pool_manager.h#L58) | [page](reference/src/buffer/buffer_pool_manager.h.md) |
| `AlterAction` | enum | [ast.h:351](../../src/parser/ast/ast.h#L351) | [page](reference/src/parser/ast/ast.h.md) |
| `AlterTableStmt` | struct | [ast.h:355](../../src/parser/ast/ast.h#L355) | [page](reference/src/parser/ast/ast.h.md) |
| `AnalysisResult` | struct | [recovery_manager.h:71](../../src/recovery/recovery_manager.h#L71) | [page](reference/src/recovery/recovery_manager.h.md) |
| `Arena` | class | [arena.h:23](../../src/common/arena.h#L23) | [page](reference/src/common/arena.h.md) |
| `Arena::Block` | struct | [arena.h:75](../../src/common/arena.h#L75) | [page](reference/src/common/arena.h.md) |
| `BaseTableRef` | struct | [ast.h:199](../../src/parser/ast/ast.h#L199) | [page](reference/src/parser/ast/ast.h.md) |
| `BetweenExpr` | struct | [ast.h:101](../../src/parser/ast/ast.h#L101) | [page](reference/src/parser/ast/ast.h.md) |
| `BinaryOp` | enum | [ast.h:75](../../src/parser/ast/ast.h#L75) | [page](reference/src/parser/ast/ast.h.md) |
| `BinaryOpExpr` | struct | [ast.h:82](../../src/parser/ast/ast.h#L82) | [page](reference/src/parser/ast/ast.h.md) |
| `Binder` | class | [binder.h:57](../../src/planner/binder.h#L57) | [page](reference/src/planner/binder.h.md) |
| `Binder::CallKind` | enum | [binder.h:263](../../src/planner/binder.h#L263) | [page](reference/src/planner/binder.h.md) |
| `Binder::ColumnRange` | struct | [binder.h:232](../../src/planner/binder.h#L232) | [page](reference/src/planner/binder.h.md) |
| `Binder::Correlation` | struct | [binder.h:170](../../src/planner/binder.h#L170) | [page](reference/src/planner/binder.h.md) |
| `Binder::Nested` | enum | [binder.h:177](../../src/planner/binder.h#L177) | [page](reference/src/planner/binder.h.md) |
| `Binder::QueryState` | struct | [binder.h:158](../../src/planner/binder.h#L158) | [page](reference/src/planner/binder.h.md) |
| `Binder::RangeBound` | struct | [binder.h:228](../../src/planner/binder.h#L228) | [page](reference/src/planner/binder.h.md) |
| `Binder::ScopeEntry` | struct | [binder.h:82](../../src/planner/binder.h#L82) | [page](reference/src/planner/binder.h.md) |
| `Binder::Windows` | struct | [binder.h:146](../../src/planner/binder.h#L146) | [page](reference/src/planner/binder.h.md) |
| `Binder::Write` | enum | [binder.h:138](../../src/planner/binder.h#L138) | [page](reference/src/planner/binder.h.md) |
| `BoundAggregateRef` | struct | [bound_expression.h:112](../../src/planner/bound_expression.h#L112) | [page](reference/src/planner/bound_expression.h.md) |
| `BoundBetween` | struct | [bound_expression.h:67](../../src/planner/bound_expression.h#L67) | [page](reference/src/planner/bound_expression.h.md) |
| `BoundBinaryOp` | struct | [bound_expression.h:51](../../src/planner/bound_expression.h#L51) | [page](reference/src/planner/bound_expression.h.md) |
| `BoundCase` | struct | [bound_expression.h:80](../../src/planner/bound_expression.h#L80) | [page](reference/src/planner/bound_expression.h.md) |
| `BoundCase::Branch` | struct | [bound_expression.h:81](../../src/planner/bound_expression.h#L81) | [page](reference/src/planner/bound_expression.h.md) |
| `BoundCheck` | struct | [logical_plan.h:302](../../src/planner/logical_plan.h#L302) | [page](reference/src/planner/logical_plan.h.md) |
| `BoundColumnRef` | struct | [bound_expression.h:45](../../src/planner/bound_expression.h#L45) | [page](reference/src/planner/bound_expression.h.md) |
| `BoundConstant` | struct | [bound_expression.h:35](../../src/planner/bound_expression.h#L35) | [page](reference/src/planner/bound_expression.h.md) |
| `BoundExpr` | struct | [bound_expression.h:29](../../src/planner/bound_expression.h#L29) | [page](reference/src/planner/bound_expression.h.md) |
| `BoundExprType` | enum | [bound_expression.h:24](../../src/planner/bound_expression.h#L24) | [page](reference/src/planner/bound_expression.h.md) |
| `BoundFunction` | struct | [bound_expression.h:97](../../src/planner/bound_expression.h#L97) | [page](reference/src/planner/bound_expression.h.md) |
| `BoundInList` | struct | [bound_expression.h:74](../../src/planner/bound_expression.h#L74) | [page](reference/src/planner/bound_expression.h.md) |
| `BoundIsNull` | struct | [bound_expression.h:62](../../src/planner/bound_expression.h#L62) | [page](reference/src/planner/bound_expression.h.md) |
| `BoundOuterRef` | struct | [bound_expression.h:140](../../src/planner/bound_expression.h#L140) | [page](reference/src/planner/bound_expression.h.md) |
| `BoundParameter` | struct | [bound_expression.h:145](../../src/planner/bound_expression.h#L145) | [page](reference/src/planner/bound_expression.h.md) |
| `Bounds` | struct | [stack_guard.cpp:10](../../src/common/stack_guard.cpp#L10) | [page](reference/src/common/stack_guard.cpp.md) |
| `BoundStatement` | struct | [binder.h:34](../../src/planner/binder.h#L34) | [page](reference/src/planner/binder.h.md) |
| `BoundSubquery` | struct | [bound_expression.h:131](../../src/planner/bound_expression.h#L131) | [page](reference/src/planner/bound_expression.h.md) |
| `BoundUnaryOp` | struct | [bound_expression.h:57](../../src/planner/bound_expression.h#L57) | [page](reference/src/planner/bound_expression.h.md) |
| `BPlusTree` | class | [b_plus_tree.h:88](../../src/index/b_plus_tree.h#L88) | [page](reference/src/index/b_plus_tree.h.md) |
| `BPlusTree::PathEntry` | struct | [b_plus_tree.h:235](../../src/index/b_plus_tree.h#L235) | [page](reference/src/index/b_plus_tree.h.md) |
| `BPlusTree::Step` | struct | [b_plus_tree.h:241](../../src/index/b_plus_tree.h#L241) | [page](reference/src/index/b_plus_tree.h.md) |
| `BPlusTree::Structure` | struct | [b_plus_tree.h:220](../../src/index/b_plus_tree.h#L220) | [page](reference/src/index/b_plus_tree.h.md) |
| `BufferPoolManager` | class | [buffer_pool_manager.h:113](../../src/buffer/buffer_pool_manager.h#L113) | [page](reference/src/buffer/buffer_pool_manager.h.md) |
| `BufferPoolManager::PendingFree` | struct | [buffer_pool_manager.h:209](../../src/buffer/buffer_pool_manager.h#L209) | [page](reference/src/buffer/buffer_pool_manager.h.md) |
| `BufferPoolOptions` | struct | [buffer_pool_manager.h:34](../../src/buffer/buffer_pool_manager.h#L34) | [page](reference/src/buffer/buffer_pool_manager.h.md) |
| `BufferPoolShard` | class | [buffer_pool_manager.h:74](../../src/buffer/buffer_pool_manager.h#L74) | [page](reference/src/buffer/buffer_pool_manager.h.md) |
| `BufferPoolStats` | struct | [buffer_pool_manager.h:42](../../src/buffer/buffer_pool_manager.h#L42) | [page](reference/src/buffer/buffer_pool_manager.h.md) |
| `CaseExpr` | struct | [ast.h:114](../../src/parser/ast/ast.h#L114) | [page](reference/src/parser/ast/ast.h.md) |
| `CaseExpr::Branch` | struct | [ast.h:115](../../src/parser/ast/ast.h#L115) | [page](reference/src/parser/ast/ast.h.md) |
| `CastExpr` | struct | [ast.h:189](../../src/parser/ast/ast.h#L189) | [page](reference/src/parser/ast/ast.h.md) |
| `Catalog` | class | [catalog.h:153](../../src/catalog/catalog.h#L153) | [page](reference/src/catalog/catalog.h.md) |
| `CheckInfo` | struct | [catalog.h:88](../../src/catalog/catalog.h#L88) | [page](reference/src/catalog/catalog.h.md) |
| `ChecksumAlgo` | enum | [database_header.h:32](../../src/storage/disk/database_header.h#L32) | [page](reference/src/storage/disk/database_header.h.md) |
| `ClockReplacer` | class | [clock_replacer.h:19](../../src/buffer/replacer/clock_replacer.h#L19) | [page](reference/src/buffer/replacer/clock_replacer.h.md) |
| `ClockReplacer::Slot` | struct | [clock_replacer.h:31](../../src/buffer/replacer/clock_replacer.h#L31) | [page](reference/src/buffer/replacer/clock_replacer.h.md) |
| `Column` | struct | [schema.h:20](../../src/catalog/schema.h#L20) | [page](reference/src/catalog/schema.h.md) |
| `ColumnDef` | struct | [ast.h:283](../../src/parser/ast/ast.h#L283) | [page](reference/src/parser/ast/ast.h.md) |
| `ColumnRefExpr` | struct | [ast.h:59](../../src/parser/ast/ast.h#L59) | [page](reference/src/parser/ast/ast.h.md) |
| `CommonTable` | struct | [ast.h:234](../../src/parser/ast/ast.h#L234) | [page](reference/src/parser/ast/ast.h.md) |
| `Connection` | class | [database.h:83](../../src/api/database.h#L83) | [page](reference/src/api/database.h.md) |
| `Connection::Savepoint` | struct | [database.h:130](../../src/api/database.h#L130) | [page](reference/src/api/database.h.md) |
| `ConstraintDef` | struct | [ast.h:295](../../src/parser/ast/ast.h#L295) | [page](reference/src/parser/ast/ast.h.md) |
| `ConstSlottedPage` | class | [slotted_page.h:66](../../src/storage/page/slotted_page.h#L66) | [page](reference/src/storage/page/slotted_page.h.md) |
| `CostModel` | class | [cost_model.h:48](../../src/planner/cost_model.h#L48) | [page](reference/src/planner/cost_model.h.md) |
| `Crc32cImpl` | enum | [crc32c.h:22](../../src/common/crc32c.h#L22) | [page](reference/src/common/crc32c.h.md) |
| `CreateIndexStmt` | struct | [ast.h:338](../../src/parser/ast/ast.h#L338) | [page](reference/src/parser/ast/ast.h.md) |
| `CreateTableStmt` | struct | [ast.h:306](../../src/parser/ast/ast.h#L306) | [page](reference/src/parser/ast/ast.h.md) |
| `CreateTableStmt::UniqueKey` | struct | [ast.h:307](../../src/parser/ast/ast.h#L307) | [page](reference/src/parser/ast/ast.h.md) |
| `CreateViewStmt` | struct | [ast.h:320](../../src/parser/ast/ast.h#L320) | [page](reference/src/parser/ast/ast.h.md) |
| `Database` | class | [database.h:50](../../src/api/database.h#L50) | [page](reference/src/api/database.h.md) |
| `DatabaseFlags` | enum | [database_header.h:34](../../src/storage/disk/database_header.h#L34) | [page](reference/src/storage/disk/database_header.h.md) |
| `DatabaseHeader` | struct | [database_header.h:38](../../src/storage/disk/database_header.h#L38) | [page](reference/src/storage/disk/database_header.h.md) |
| `DatabaseOptions` | struct | [database.h:40](../../src/api/database.h#L40) | [page](reference/src/api/database.h.md) |
| `DdlChanges` | struct | [catalog.h:140](../../src/catalog/catalog.h#L140) | [page](reference/src/catalog/catalog.h.md) |
| `DecimalRounding` | enum | [decimal.h:31](../../src/common/decimal.h#L31) | [page](reference/src/common/decimal.h.md) |
| `DeleteStmt` | struct | [ast.h:278](../../src/parser/ast/ast.h#L278) | [page](reference/src/parser/ast/ast.h.md) |
| `DerivedExecutor` | class | [executor.cpp:1142](../../src/execution/executor.cpp#L1142) | [page](reference/src/execution/executor.cpp.md) |
| `DiskManager` | class | [disk_manager.h:46](../../src/storage/disk/disk_manager.h#L46) | [page](reference/src/storage/disk/disk_manager.h.md) |
| `DiskManagerOptions` | struct | [disk_manager.h:27](../../src/storage/disk/disk_manager.h#L27) | [page](reference/src/storage/disk/disk_manager.h.md) |
| `DiskStats` | struct | [disk_manager.h:38](../../src/storage/disk/disk_manager.h#L38) | [page](reference/src/storage/disk/disk_manager.h.md) |
| `DistinctExecutor` | class | [executor.cpp:1114](../../src/execution/executor.cpp#L1114) | [page](reference/src/execution/executor.cpp.md) |
| `DropIndexStmt` | struct | [ast.h:346](../../src/parser/ast/ast.h#L346) | [page](reference/src/parser/ast/ast.h.md) |
| `DropTableStmt` | struct | [ast.h:333](../../src/parser/ast/ast.h#L333) | [page](reference/src/parser/ast/ast.h.md) |
| `DropViewStmt` | struct | [ast.h:328](../../src/parser/ast/ast.h#L328) | [page](reference/src/parser/ast/ast.h.md) |
| `Engine` | class | [engine.h:50](../../src/engine/engine.h#L50) | [page](reference/src/engine/engine.h.md) |
| `EngineOptions` | struct | [engine.h:36](../../src/engine/engine.h#L36) | [page](reference/src/engine/engine.h.md) |
| `EvalContext` | struct | [expression_evaluator.h:62](../../src/execution/expression_evaluator.h#L62) | [page](reference/src/execution/expression_evaluator.h.md) |
| `ExecutionContext` | struct | [executor.h:76](../../src/execution/executor.h#L76) | [page](reference/src/execution/executor.h.md) |
| `Executor` | class | [executor.h:100](../../src/execution/executor.h#L100) | [page](reference/src/execution/executor.h.md) |
| `ExistsExpr` | struct | [ast.h:178](../../src/parser/ast/ast.h#L178) | [page](reference/src/parser/ast/ast.h.md) |
| `ExplainStmt` | struct | [ast.h:370](../../src/parser/ast/ast.h#L370) | [page](reference/src/parser/ast/ast.h.md) |
| `Expr` | struct | [ast.h:53](../../src/parser/ast/ast.h#L53) | [page](reference/src/parser/ast/ast.h.md) |
| `ExpressionEvaluator` | class | [expression_evaluator.h:94](../../src/execution/expression_evaluator.h#L94) | [page](reference/src/execution/expression_evaluator.h.md) |
| `fault::FaultKind` | enum | [fault_injection.h:24](../../src/storage/disk/fault_injection.h#L24) | [page](reference/src/storage/disk/fault_injection.h.md) |
| `fault::Injector` | struct | [fault_injection.h:31](../../src/storage/disk/fault_injection.h#L31) | [page](reference/src/storage/disk/fault_injection.h.md) |
| `FileHandle` | class | [file_handle.h:52](../../src/storage/disk/file_handle.h#L52) | [page](reference/src/storage/disk/file_handle.h.md) |
| `FilterExecutor` | class | [executor.cpp:404](../../src/execution/executor.cpp#L404) | [page](reference/src/execution/executor.cpp.md) |
| `Fixture` | struct | [btree_bench.cpp:21](../../benchmarks/micro/btree_bench.cpp#L21) | [page](reference/benchmarks/micro/btree_bench.cpp.md) |
| `Fixture` | struct | [btree_concurrency_bench.cpp:30](../../benchmarks/micro/btree_concurrency_bench.cpp#L30) | [page](reference/benchmarks/micro/btree_concurrency_bench.cpp.md) |
| `Fixture` | struct | [table_heap_bench.cpp:22](../../benchmarks/micro/table_heap_bench.cpp#L22) | [page](reference/benchmarks/micro/table_heap_bench.cpp.md) |
| `ForeignKeyAction` | enum | [foreign_key_action.h:9](../../src/common/foreign_key_action.h#L9) | [page](reference/src/common/foreign_key_action.h.md) |
| `ForeignKeyInfo` | struct | [catalog.h:94](../../src/catalog/catalog.h#L94) | [page](reference/src/catalog/catalog.h.md) |
| `Frame` | struct | [frame.h:36](../../src/buffer/frame.h#L36) | [page](reference/src/buffer/frame.h.md) |
| `FrameState` | enum | [frame.h:17](../../src/buffer/frame.h#L17) | [page](reference/src/buffer/frame.h.md) |
| `FunctionCallExpr` | struct | [ast.h:156](../../src/parser/ast/ast.h#L156) | [page](reference/src/parser/ast/ast.h.md) |
| `HashJoinExecutor` | class | [executor.cpp:770](../../src/execution/executor.cpp#L770) | [page](reference/src/execution/executor.cpp.md) |
| `HashJoinExecutor::Candidate` | struct | [executor.cpp:957](../../src/execution/executor.cpp#L957) | [page](reference/src/execution/executor.cpp.md) |
| `IndexBound` | struct | [value_cast.h:52](../../src/common/value_cast.h#L52) | [page](reference/src/common/value_cast.h.md) |
| `IndexBound::Kind` | enum | [value_cast.h:53](../../src/common/value_cast.h#L53) | [page](reference/src/common/value_cast.h.md) |
| `IndexInfo` | struct | [catalog.h:76](../../src/catalog/catalog.h#L76) | [page](reference/src/catalog/catalog.h.md) |
| `IndexIterator` | class | [b_plus_tree.h:43](../../src/index/b_plus_tree.h#L43) | [page](reference/src/index/b_plus_tree.h.md) |
| `IndexScanExecutor` | class | [executor.cpp:131](../../src/execution/executor.cpp#L131) | [page](reference/src/execution/executor.cpp.md) |
| `InfixPower` | struct | [parse_expression.cpp:27](../../src/parser/parse_expression.cpp#L27) | [page](reference/src/parser/parse_expression.cpp.md) |
| `InListExpr` | struct | [ast.h:108](../../src/parser/ast/ast.h#L108) | [page](reference/src/parser/ast/ast.h.md) |
| `InsertStmt` | struct | [ast.h:261](../../src/parser/ast/ast.h#L261) | [page](reference/src/parser/ast/ast.h.md) |
| `InSubqueryExpr` | struct | [ast.h:183](../../src/parser/ast/ast.h#L183) | [page](reference/src/parser/ast/ast.h.md) |
| `InternalEntry` | struct | [b_plus_tree_page.h:56](../../src/index/b_plus_tree_page.h#L56) | [page](reference/src/index/b_plus_tree_page.h.md) |
| `InternalPage` | class | [b_plus_tree_page.h:151](../../src/index/b_plus_tree_page.h#L151) | [page](reference/src/index/b_plus_tree_page.h.md) |
| `InternalView` | class | [b_plus_tree_page.h:130](../../src/index/b_plus_tree_page.h#L130) | [page](reference/src/index/b_plus_tree_page.h.md) |
| `IsNullExpr` | struct | [ast.h:96](../../src/parser/ast/ast.h#L96) | [page](reference/src/parser/ast/ast.h.md) |
| `IsolationLevel` | enum | [transaction.h:20](../../src/concurrency/transaction.h#L20) | [page](reference/src/concurrency/transaction.h.md) |
| `JoinAlgorithm` | enum | [executor.h:127](../../src/execution/executor.h#L127) | [page](reference/src/execution/executor.h.md) |
| `JoinRef` | struct | [ast.h:214](../../src/parser/ast/ast.h#L214) | [page](reference/src/parser/ast/ast.h.md) |
| `JoinType` | enum | [ast.h:211](../../src/parser/ast/ast.h#L211) | [page](reference/src/parser/ast/ast.h.md) |
| `KeyColumn` | struct | [key_codec.h:68](../../src/index/key_codec.h#L68) | [page](reference/src/index/key_codec.h.md) |
| `KeySchema` | class | [key_codec.h:77](../../src/index/key_codec.h#L77) | [page](reference/src/index/key_codec.h.md) |
| `KeySet` | class | [executor.cpp:1594](../../src/execution/executor.cpp#L1594) | [page](reference/src/execution/executor.cpp.md) |
| `KeySet::Entry` | struct | [executor.cpp:1596](../../src/execution/executor.cpp#L1596) | [page](reference/src/execution/executor.cpp.md) |
| `KeywordEntry` | struct | [lexer.cpp:13](../../src/parser/lexer.cpp#L13) | [page](reference/src/parser/lexer.cpp.md) |
| `LeafEntry` | struct | [b_plus_tree_page.h:52](../../src/index/b_plus_tree_page.h#L52) | [page](reference/src/index/b_plus_tree_page.h.md) |
| `LeafPage` | class | [b_plus_tree_page.h:105](../../src/index/b_plus_tree_page.h#L105) | [page](reference/src/index/b_plus_tree_page.h.md) |
| `LeafView` | class | [b_plus_tree_page.h:86](../../src/index/b_plus_tree_page.h#L86) | [page](reference/src/index/b_plus_tree_page.h.md) |
| `Lexer` | class | [lexer.h:14](../../src/parser/lexer.h#L14) | [page](reference/src/parser/lexer.h.md) |
| `LimitExecutor` | class | [executor.cpp:522](../../src/execution/executor.cpp#L522) | [page](reference/src/execution/executor.cpp.md) |
| `LiteralExpr` | struct | [ast.h:55](../../src/parser/ast/ast.h#L55) | [page](reference/src/parser/ast/ast.h.md) |
| `LockManager` | class | [lock_manager.h:45](../../src/concurrency/lock_manager.h#L45) | [page](reference/src/concurrency/lock_manager.h.md) |
| `LockManager::LockQueue` | struct | [lock_manager.h:121](../../src/concurrency/lock_manager.h#L121) | [page](reference/src/concurrency/lock_manager.h.md) |
| `LockManager::LockRequest` | struct | [lock_manager.h:115](../../src/concurrency/lock_manager.h#L115) | [page](reference/src/concurrency/lock_manager.h.md) |
| `LockManager::ReaderSlot` | struct | [lock_manager.h:110](../../src/concurrency/lock_manager.h#L110) | [page](reference/src/concurrency/lock_manager.h.md) |
| `LockManager::TableEntry` | struct | [lock_manager.h:145](../../src/concurrency/lock_manager.h#L145) | [page](reference/src/concurrency/lock_manager.h.md) |
| `LockMode` | enum | [transaction.h:41](../../src/concurrency/transaction.h#L41) | [page](reference/src/concurrency/transaction.h.md) |
| `LogFlushInterface` | class | [log_flush_interface.h:14](../../src/buffer/log_flush_interface.h#L14) | [page](reference/src/buffer/log_flush_interface.h.md) |
| `LogicalAggregate` | struct | [logical_plan.h:141](../../src/planner/logical_plan.h#L141) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalAggregate::Aggregate` | struct | [logical_plan.h:144](../../src/planner/logical_plan.h#L144) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalAlterTable` | struct | [logical_plan.h:307](../../src/planner/logical_plan.h#L307) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalCreateIndex` | struct | [logical_plan.h:275](../../src/planner/logical_plan.h#L275) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalCreateTable` | struct | [logical_plan.h:250](../../src/planner/logical_plan.h#L250) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalCreateTable::Key` | struct | [logical_plan.h:255](../../src/planner/logical_plan.h#L255) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalCreateView` | struct | [logical_plan.h:289](../../src/planner/logical_plan.h#L289) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalDelete` | struct | [logical_plan.h:245](../../src/planner/logical_plan.h#L245) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalDerived` | struct | [logical_plan.h:205](../../src/planner/logical_plan.h#L205) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalDistinct` | struct | [logical_plan.h:199](../../src/planner/logical_plan.h#L199) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalDropIndex` | struct | [logical_plan.h:284](../../src/planner/logical_plan.h#L284) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalDropTable` | struct | [logical_plan.h:270](../../src/planner/logical_plan.h#L270) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalDropView` | struct | [logical_plan.h:296](../../src/planner/logical_plan.h#L296) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalFilter` | struct | [logical_plan.h:117](../../src/planner/logical_plan.h#L117) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalGet` | struct | [logical_plan.h:39](../../src/planner/logical_plan.h#L39) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalIndexScan` | struct | [logical_plan.h:78](../../src/planner/logical_plan.h#L78) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalInsert` | struct | [logical_plan.h:218](../../src/planner/logical_plan.h#L218) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalJoin` | struct | [logical_plan.h:52](../../src/planner/logical_plan.h#L52) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalLimit` | struct | [logical_plan.h:193](../../src/planner/logical_plan.h#L193) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalOp` | struct | [logical_plan.h:30](../../src/planner/logical_plan.h#L30) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalOpType` | enum | [logical_plan.h:23](../../src/planner/logical_plan.h#L23) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalProjection` | struct | [logical_plan.h:122](../../src/planner/logical_plan.h#L122) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalSetOp` | struct | [logical_plan.h:210](../../src/planner/logical_plan.h#L210) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalSort` | struct | [logical_plan.h:155](../../src/planner/logical_plan.h#L155) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalSort::SortKey` | struct | [logical_plan.h:157](../../src/planner/logical_plan.h#L157) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalTransaction` | struct | [logical_plan.h:324](../../src/planner/logical_plan.h#L324) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalUpdate` | struct | [logical_plan.h:238](../../src/planner/logical_plan.h#L238) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalWindow` | struct | [logical_plan.h:171](../../src/planner/logical_plan.h#L171) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalWindow::Function` | struct | [logical_plan.h:179](../../src/planner/logical_plan.h#L179) | [page](reference/src/planner/logical_plan.h.md) |
| `LogicalWindow::Window` | struct | [logical_plan.h:175](../../src/planner/logical_plan.h#L175) | [page](reference/src/planner/logical_plan.h.md) |
| `LogManager` | class | [log_manager.h:67](../../src/recovery/log_manager.h#L67) | [page](reference/src/recovery/log_manager.h.md) |
| `LogManagerOptions` | struct | [log_manager.h:41](../../src/recovery/log_manager.h#L41) | [page](reference/src/recovery/log_manager.h.md) |
| `LogRecord` | struct | [log_record.h:76](../../src/recovery/log_record.h#L76) | [page](reference/src/recovery/log_record.h.md) |
| `LogRecordType` | enum | [log_record.h:35](../../src/recovery/log_record.h#L35) | [page](reference/src/recovery/log_record.h.md) |
| `LogStats` | struct | [log_manager.h:52](../../src/recovery/log_manager.h#L52) | [page](reference/src/recovery/log_manager.h.md) |
| `LruKReplacer` | class | [lru_k_replacer.h:34](../../src/buffer/replacer/lru_k_replacer.h#L34) | [page](reference/src/buffer/replacer/lru_k_replacer.h.md) |
| `LruKReplacer::Entry` | struct | [lru_k_replacer.h:48](../../src/buffer/replacer/lru_k_replacer.h#L48) | [page](reference/src/buffer/replacer/lru_k_replacer.h.md) |
| `LruReplacer` | class | [lru_replacer.h:19](../../src/buffer/replacer/lru_replacer.h#L19) | [page](reference/src/buffer/replacer/lru_replacer.h.md) |
| `LruReplacer::Node` | struct | [lru_replacer.h:33](../../src/buffer/replacer/lru_replacer.h#L33) | [page](reference/src/buffer/replacer/lru_replacer.h.md) |
| `NestedLoopJoinExecutor` | class | [executor.cpp:628](../../src/execution/executor.cpp#L628) | [page](reference/src/execution/executor.cpp.md) |
| `Node` | struct | [ast.h:46](../../src/parser/ast/ast.h#L46) | [page](reference/src/parser/ast/ast.h.md) |
| `NodeType` | enum | [ast.h:28](../../src/parser/ast/ast.h#L28) | [page](reference/src/parser/ast/ast.h.md) |
| `NodeView` | class | [b_plus_tree_page.h:62](../../src/index/b_plus_tree_page.h#L62) | [page](reference/src/index/b_plus_tree_page.h.md) |
| `NullOrder` | enum | [key_codec.h:66](../../src/index/key_codec.h#L66) | [page](reference/src/index/key_codec.h.md) |
| `OpenFlags` | enum | [file_handle.h:17](../../src/storage/disk/file_handle.h#L17) | [page](reference/src/storage/disk/file_handle.h.md) |
| `OrderByItem` | struct | [ast.h:129](../../src/parser/ast/ast.h#L129) | [page](reference/src/parser/ast/ast.h.md) |
| `Outcome` | struct | [replacer_bench.cpp:98](../../benchmarks/micro/replacer_bench.cpp#L98) | [page](reference/benchmarks/micro/replacer_bench.cpp.md) |
| `OwnedMark` | struct | [read_marks.cpp:10](../../src/buffer/read_marks.cpp#L10) | [page](reference/src/buffer/read_marks.cpp.md) |
| `Owner` | struct | [read_marks.cpp:24](../../src/buffer/read_marks.cpp#L24) | [page](reference/src/buffer/read_marks.cpp.md) |
| `PageGuard` | class | [page_guard.h:26](../../src/buffer/page_guard.h#L26) | [page](reference/src/buffer/page_guard.h.md) |
| `PageHeader` | struct | [page_layout.h:81](../../src/storage/page/page_layout.h#L81) | [page](reference/src/storage/page/page_layout.h.md) |
| `PageType` | enum | [page_layout.h:49](../../src/storage/page/page_layout.h#L49) | [page](reference/src/storage/page/page_layout.h.md) |
| `ParameterExpr` | struct | [ast.h:71](../../src/parser/ast/ast.h#L71) | [page](reference/src/parser/ast/ast.h.md) |
| `Parser` | class | [parser.h:49](../../src/parser/parser.h#L49) | [page](reference/src/parser/parser.h.md) |
| `Parser::Nesting` | class | [parser.h:149](../../src/parser/parser.h#L149) | [page](reference/src/parser/parser.h.md) |
| `ParseResult` | struct | [parser.h:31](../../src/parser/parser.h#L31) | [page](reference/src/parser/parser.h.md) |
| `PlanCost` | struct | [cost_model.h:38](../../src/planner/cost_model.h#L38) | [page](reference/src/planner/cost_model.h.md) |
| `ProjectionExecutor` | class | [executor.cpp:456](../../src/execution/executor.cpp#L456) | [page](reference/src/execution/executor.cpp.md) |
| `QueryResult` | struct | [executor.h:129](../../src/execution/executor.h#L129) | [page](reference/src/execution/executor.h.md) |
| `Reader` | class | [main.cpp:72](../../tools/slate-dump/main.cpp#L72) | [page](reference/tools/slate-dump/main.cpp.md) |
| `ReadMarks` | class | [read_marks.h:15](../../src/buffer/read_marks.h#L15) | [page](reference/src/buffer/read_marks.h.md) |
| `ReadPageGuard` | class | [page_guard.h:78](../../src/buffer/page_guard.h#L78) | [page](reference/src/buffer/page_guard.h.md) |
| `RecoveryManager` | class | [recovery_manager.h:125](../../src/recovery/recovery_manager.h#L125) | [page](reference/src/recovery/recovery_manager.h.md) |
| `RecoveryReport` | struct | [engine.h:43](../../src/engine/engine.h#L43) | [page](reference/src/engine/engine.h.md) |
| `RedoStats` | struct | [recovery_manager.h:97](../../src/recovery/recovery_manager.h#L97) | [page](reference/src/recovery/recovery_manager.h.md) |
| `Ref` | struct | [replacer_bench.cpp:28](../../benchmarks/micro/replacer_bench.cpp#L28) | [page](reference/benchmarks/micro/replacer_bench.cpp.md) |
| `Replacer` | class | [replacer.h:41](../../src/buffer/replacer/replacer.h#L41) | [page](reference/src/buffer/replacer/replacer.h.md) |
| `ReplacerConfig` | struct | [replacer.h:55](../../src/buffer/replacer/replacer.h#L55) | [page](reference/src/buffer/replacer/replacer.h.md) |
| `ReplacerPolicy` | enum | [replacer.h:37](../../src/buffer/replacer/replacer.h#L37) | [page](reference/src/buffer/replacer/replacer.h.md) |
| `Result` | class | [status.h:128](../../include/slate/status.h#L128) | [page](reference/include/slate/status.h.md) |
| `RID` | struct | [tuple.h:20](../../src/storage/tuple/tuple.h#L20) | [page](reference/src/storage/tuple/tuple.h.md) |
| `RidHash` | struct | [tuple.h:44](../../src/storage/tuple/tuple.h#L44) | [page](reference/src/storage/tuple/tuple.h.md) |
| `Row` | struct | [executor.h:50](../../src/execution/executor.h#L50) | [page](reference/src/execution/executor.h.md) |
| `RowLockInterface` | class | [lock_interface.h:18](../../src/storage/table/lock_interface.h#L18) | [page](reference/src/storage/table/lock_interface.h.md) |
| `RowWriter` | class | [executor.cpp:1644](../../src/execution/executor.cpp#L1644) | [page](reference/src/execution/executor.cpp.md) |
| `RowWriter::Change` | struct | [executor.cpp:1649](../../src/execution/executor.cpp#L1649) | [page](reference/src/execution/executor.cpp.md) |
| `RowWriter::Work` | struct | [executor.cpp:1763](../../src/execution/executor.cpp#L1763) | [page](reference/src/execution/executor.cpp.md) |
| `ScalarFunction` | enum | [bound_expression.h:90](../../src/planner/bound_expression.h#L90) | [page](reference/src/planner/bound_expression.h.md) |
| `Schema` | class | [schema.h:37](../../src/catalog/schema.h#L37) | [page](reference/src/catalog/schema.h.md) |
| `SelectItem` | struct | [ast.h:225](../../src/parser/ast/ast.h#L225) | [page](reference/src/parser/ast/ast.h.md) |
| `SelectStmt` | struct | [ast.h:243](../../src/parser/ast/ast.h#L243) | [page](reference/src/parser/ast/ast.h.md) |
| `SeqScanExecutor` | class | [executor.cpp:21](../../src/execution/executor.cpp#L21) | [page](reference/src/execution/executor.cpp.md) |
| `Sessions` | struct | [database.h:34](../../src/api/database.h#L34) | [page](reference/src/api/database.h.md) |
| `SetOp` | enum | [ast.h:230](../../src/parser/ast/ast.h#L230) | [page](reference/src/parser/ast/ast.h.md) |
| `SetOpExecutor` | class | [executor.cpp:1162](../../src/execution/executor.cpp#L1162) | [page](reference/src/execution/executor.cpp.md) |
| `SlidingAggregate` | class | [window_executor.cpp:23](../../src/execution/window_executor.cpp#L23) | [page](reference/src/execution/window_executor.cpp.md) |
| `SlotState` | enum | [slotted_page.h:47](../../src/storage/page/slotted_page.h#L47) | [page](reference/src/storage/page/slotted_page.h.md) |
| `SlottedPage` | class | [slotted_page.h:108](../../src/storage/page/slotted_page.h#L108) | [page](reference/src/storage/page/slotted_page.h.md) |
| `SortExecutor` | class | [executor.cpp:556](../../src/execution/executor.cpp#L556) | [page](reference/src/execution/executor.cpp.md) |
| `SortOrder` | enum | [key_codec.h:65](../../src/index/key_codec.h#L65) | [page](reference/src/index/key_codec.h.md) |
| `SourceLocation` | struct | [ast.h:41](../../src/parser/ast/ast.h#L41) | [page](reference/src/parser/ast/ast.h.md) |
| `Spec` | struct | [binder_window.cpp:13](../../src/planner/binder_window.cpp#L13) | [page](reference/src/planner/binder_window.cpp.md) |
| `Stack` | struct | [04_catalog_persistence.cpp:20](../../examples/04_catalog_persistence.cpp#L20) | [page](reference/examples/04_catalog_persistence.cpp.md) |
| `StarExpr` | struct | [ast.h:67](../../src/parser/ast/ast.h#L67) | [page](reference/src/parser/ast/ast.h.md) |
| `Statement` | struct | [ast.h:223](../../src/parser/ast/ast.h#L223) | [page](reference/src/parser/ast/ast.h.md) |
| `Status` | class | [status.h:63](../../include/slate/status.h#L63) | [page](reference/include/slate/status.h.md) |
| `Status::State` | struct | [status.h:114](../../include/slate/status.h#L114) | [page](reference/include/slate/status.h.md) |
| `StatusCode` | enum | [status.h:21](../../include/slate/status.h#L21) | [page](reference/include/slate/status.h.md) |
| `StorageRef` | struct | [catalog.h:132](../../src/catalog/catalog.h#L132) | [page](reference/src/catalog/catalog.h.md) |
| `StructureChange` | class | [b_plus_tree.cpp:120](../../src/index/b_plus_tree.cpp#L120) | [page](reference/src/index/b_plus_tree.cpp.md) |
| `StructureChange::Page` | struct | [b_plus_tree.cpp:122](../../src/index/b_plus_tree.cpp#L122) | [page](reference/src/index/b_plus_tree.cpp.md) |
| `SubqueryExpr` | struct | [ast.h:174](../../src/parser/ast/ast.h#L174) | [page](reference/src/parser/ast/ast.h.md) |
| `SubqueryKind` | enum | [bound_expression.h:116](../../src/planner/bound_expression.h#L116) | [page](reference/src/planner/bound_expression.h.md) |
| `SubqueryRef` | struct | [ast.h:205](../../src/parser/ast/ast.h#L205) | [page](reference/src/parser/ast/ast.h.md) |
| `SubqueryResult` | struct | [expression_evaluator.h:33](../../src/execution/expression_evaluator.h#L33) | [page](reference/src/execution/expression_evaluator.h.md) |
| `SubqueryRunner` | class | [executor.cpp:2325](../../src/execution/executor.cpp#L2325) | [page](reference/src/execution/executor.cpp.md) |
| `SubqueryRunner::Known` | struct | [executor.cpp:2353](../../src/execution/executor.cpp#L2353) | [page](reference/src/execution/executor.cpp.md) |
| `SubquerySource` | class | [expression_evaluator.h:44](../../src/execution/expression_evaluator.h#L44) | [page](reference/src/execution/expression_evaluator.h.md) |
| `SyncMode` | enum | [file_handle.h:43](../../src/storage/disk/file_handle.h#L43) | [page](reference/src/storage/disk/file_handle.h.md) |
| `SystemTable` | struct | [catalog.cpp:119](../../src/catalog/catalog.cpp#L119) | [page](reference/src/catalog/catalog.cpp.md) |
| `TableHeap` | class | [table_heap.h:84](../../src/storage/table/table_heap.h#L84) | [page](reference/src/storage/table/table_heap.h.md) |
| `TableHeap::SlotImage` | struct | [table_heap.h:170](../../src/storage/table/table_heap.h#L170) | [page](reference/src/storage/table/table_heap.h.md) |
| `TableInfo` | struct | [catalog.h:110](../../src/catalog/catalog.h#L110) | [page](reference/src/catalog/catalog.h.md) |
| `TableIterator` | class | [table_heap.h:50](../../src/storage/table/table_heap.h#L50) | [page](reference/src/storage/table/table_heap.h.md) |
| `TableRef` | struct | [ast.h:197](../../src/parser/ast/ast.h#L197) | [page](reference/src/parser/ast/ast.h.md) |
| `TableStats` | struct | [cost_model.h:28](../../src/planner/cost_model.h#L28) | [page](reference/src/planner/cost_model.h.md) |
| `Token` | struct | [token.h:50](../../src/parser/token.h#L50) | [page](reference/src/parser/token.h.md) |
| `TokenType` | enum | [token.h:15](../../src/parser/token.h#L15) | [page](reference/src/parser/token.h.md) |
| `Transaction` | class | [transaction.h:60](../../src/concurrency/transaction.h#L60) | [page](reference/src/concurrency/transaction.h.md) |
| `Transaction::TableLock` | struct | [transaction.h:104](../../src/concurrency/transaction.h#L104) | [page](reference/src/concurrency/transaction.h.md) |
| `TransactionAction` | enum | [ast.h:364](../../src/parser/ast/ast.h#L364) | [page](reference/src/parser/ast/ast.h.md) |
| `TransactionManager` | class | [transaction_manager.h:41](../../src/concurrency/transaction_manager.h#L41) | [page](reference/src/concurrency/transaction_manager.h.md) |
| `TransactionManager::Shard` | struct | [transaction_manager.h:105](../../src/concurrency/transaction_manager.h#L105) | [page](reference/src/concurrency/transaction_manager.h.md) |
| `TransactionStmt` | struct | [ast.h:366](../../src/parser/ast/ast.h#L366) | [page](reference/src/parser/ast/ast.h.md) |
| `Trilean` | enum | [expression_evaluator.h:54](../../src/execution/expression_evaluator.h#L54) | [page](reference/src/execution/expression_evaluator.h.md) |
| `Tuple` | class | [tuple.h:119](../../src/storage/tuple/tuple.h#L119) | [page](reference/src/storage/tuple/tuple.h.md) |
| `TupleFlags` | enum | [tuple.h:66](../../src/storage/tuple/tuple.h#L66) | [page](reference/src/storage/tuple/tuple.h.md) |
| `TupleHeader` | struct | [tuple.h:77](../../src/storage/tuple/tuple.h#L77) | [page](reference/src/storage/tuple/tuple.h.md) |
| `TupleRef` | class | [tuple.h:94](../../src/storage/tuple/tuple.h#L94) | [page](reference/src/storage/tuple/tuple.h.md) |
| `TxnContext` | struct | [table_heap.h:30](../../src/storage/table/table_heap.h#L30) | [page](reference/src/storage/table/table_heap.h.md) |
| `TxnLockAdapter` | class | [txn_lock_adapter.h:25](../../src/concurrency/txn_lock_adapter.h#L25) | [page](reference/src/concurrency/txn_lock_adapter.h.md) |
| `TxnOutcome` | enum | [recovery_manager.h:56](../../src/recovery/recovery_manager.h#L56) | [page](reference/src/recovery/recovery_manager.h.md) |
| `TxnState` | enum | [transaction.h:27](../../src/concurrency/transaction.h#L27) | [page](reference/src/concurrency/transaction.h.md) |
| `TxnStats` | struct | [transaction_manager.h:34](../../src/concurrency/transaction_manager.h#L34) | [page](reference/src/concurrency/transaction_manager.h.md) |
| `TxnTableEntry` | struct | [recovery_manager.h:65](../../src/recovery/recovery_manager.h#L65) | [page](reference/src/recovery/recovery_manager.h.md) |
| `TypeId` | enum | [value.h:23](../../include/slate/value.h#L23) | [page](reference/include/slate/value.h.md) |
| `UnaryOp` | enum | [ast.h:88](../../src/parser/ast/ast.h#L88) | [page](reference/src/parser/ast/ast.h.md) |
| `UnaryOpExpr` | struct | [ast.h:91](../../src/parser/ast/ast.h#L91) | [page](reference/src/parser/ast/ast.h.md) |
| `UndoStats` | struct | [recovery_manager.h:108](../../src/recovery/recovery_manager.h#L108) | [page](reference/src/recovery/recovery_manager.h.md) |
| `UpdateStmt` | struct | [ast.h:268](../../src/parser/ast/ast.h#L268) | [page](reference/src/parser/ast/ast.h.md) |
| `UpdateStmt::Assignment` | struct | [ast.h:269](../../src/parser/ast/ast.h#L269) | [page](reference/src/parser/ast/ast.h.md) |
| `Value` | class | [value.h:73](../../include/slate/value.h#L73) | [page](reference/include/slate/value.h.md) |
| `Value::(unnamed)` | union | [value.h:188](../../include/slate/value.h#L188) | [page](reference/include/slate/value.h.md) |
| `Value::DecimalBits` | struct | [value.h:176](../../include/slate/value.h#L176) | [page](reference/include/slate/value.h.md) |
| `Value::StringRef` | struct | [value.h:183](../../include/slate/value.h#L183) | [page](reference/include/slate/value.h.md) |
| `ViewInfo` | struct | [catalog.h:104](../../src/catalog/catalog.h#L104) | [page](reference/src/catalog/catalog.h.md) |
| `Wide` | struct | [decimal.cpp:37](../../src/common/decimal.cpp#L37) | [page](reference/src/common/decimal.cpp.md) |
| `WindowExecutor` | class | [window_executor.cpp:74](../../src/execution/window_executor.cpp#L74) | [page](reference/src/execution/window_executor.cpp.md) |
| `WindowExecutor::Layout` | struct | [window_executor.cpp:118](../../src/execution/window_executor.cpp#L118) | [page](reference/src/execution/window_executor.cpp.md) |
| `WindowFrame` | struct | [ast.h:136](../../src/parser/ast/ast.h#L136) | [page](reference/src/parser/ast/ast.h.md) |
| `WindowFrame::Bound` | enum | [ast.h:137](../../src/parser/ast/ast.h#L137) | [page](reference/src/parser/ast/ast.h.md) |
| `WindowFunction` | enum | [logical_plan.h:164](../../src/planner/logical_plan.h#L164) | [page](reference/src/planner/logical_plan.h.md) |
| `WindowSpec` | struct | [ast.h:150](../../src/parser/ast/ast.h#L150) | [page](reference/src/parser/ast/ast.h.md) |
| `WritePageGuard` | class | [page_guard.h:115](../../src/buffer/page_guard.h#L115) | [page](reference/src/buffer/page_guard.h.md) |
| `Written` | struct | [decimal.cpp:140](../../src/common/decimal.cpp#L140) | [page](reference/src/common/decimal.cpp.md) |
| `Zipf` | class | [replacer_bench.cpp:34](../../benchmarks/micro/replacer_bench.cpp#L34) | [page](reference/benchmarks/micro/replacer_bench.cpp.md) |

## 18.4 Functions of types

**`AggregateExecutor`** ([executor.cpp](reference/src/execution/executor.cpp.md)): [`AggregateExecutor`](../../src/execution/executor.cpp#L985), [`Init`](../../src/execution/executor.cpp#L996), [`Next`](../../src/execution/executor.cpp#L1072), [`output_names`](../../src/execution/executor.cpp#L1090)

**`AggregateState`** ([aggregate_state.h](reference/src/execution/aggregate_state.h.md)): [`Add`](../../src/execution/aggregate_state.h#L32), [`Extreme`](../../src/execution/aggregate_state.h#L99), [`Finish`](../../src/execution/aggregate_state.h#L74), [`Merge`](../../src/execution/aggregate_state.h#L61), [`Offer`](../../src/execution/aggregate_state.h#L101)

**`AlignedSlab`** ([buffer_pool_manager.cpp](reference/src/buffer/buffer_pool_manager.cpp.md), [buffer_pool_manager.h](reference/src/buffer/buffer_pool_manager.h.md)): [`AlignedSlab`](../../src/buffer/buffer_pool_manager.cpp#L35), [`Allocate`](../../src/buffer/buffer_pool_manager.cpp#L47), [`bytes`](../../src/buffer/buffer_pool_manager.h#L67), [`operator=`](../../src/buffer/buffer_pool_manager.cpp#L38), [`~AlignedSlab`](../../src/buffer/buffer_pool_manager.cpp#L31)

**`AnalysisResult`** ([recovery_manager.cpp](reference/src/recovery/recovery_manager.cpp.md)): [`ToString`](../../src/recovery/recovery_manager.cpp#L23)

**`Arena`** ([arena.cpp](reference/src/common/arena.cpp.md), [arena.h](reference/src/common/arena.h.md)): [`AddBlock`](../../src/common/arena.cpp#L14), [`Allocate`](../../src/common/arena.cpp#L25), [`Arena`](../../src/common/arena.cpp#L11), [`BlockCount`](../../src/common/arena.h#L70), [`BytesAllocated`](../../src/common/arena.h#L69), [`BytesUsed`](../../src/common/arena.h#L68), [`CopyString`](../../src/common/arena.cpp#L56), [`Make`](../../src/common/arena.h#L43), [`MakeArray`](../../src/common/arena.h#L52), [`operator=`](../../src/common/arena.h#L32), [`Reset`](../../src/common/arena.cpp#L63), [`~Arena`](../../src/common/arena.h#L29)

**`Binder`** ([binder.cpp](reference/src/planner/binder.cpp.md), [binder.h](reference/src/planner/binder.h.md), [binder_constraints.cpp](reference/src/planner/binder_constraints.cpp.md), [binder_window.cpp](reference/src/planner/binder_window.cpp.md)): [`Bind`](../../src/planner/binder.cpp#L51), [`BindAlterConstraints`](../../src/planner/binder_constraints.cpp#L399), [`BindAlterTable`](../../src/planner/binder.cpp#L2448), [`BindCheck`](../../src/planner/binder_constraints.cpp#L80), [`BindColumnRef`](../../src/planner/binder.cpp#L291), [`BindConstraints`](../../src/planner/binder_constraints.cpp#L169), [`BindCreateIndex`](../../src/planner/binder.cpp#L2549), [`BindCreateTable`](../../src/planner/binder.cpp#L2313), [`BindCreateView`](../../src/planner/binder_constraints.cpp#L317), [`BindDefault`](../../src/planner/binder.cpp#L2299), [`BindDelete`](../../src/planner/binder.cpp#L2271), [`BindDerived`](../../src/planner/binder.cpp#L383), [`BindDropIndex`](../../src/planner/binder.cpp#L2520), [`BindDropTable`](../../src/planner/binder.cpp#L2430), [`BindDropView`](../../src/planner/binder_constraints.cpp#L345), [`Binder`](../../src/planner/binder.h#L78), [`BindExpr`](../../src/planner/binder.cpp#L803), [`BindForcingIndexes`](../../src/planner/binder.cpp#L41), [`BindForeignKey`](../../src/planner/binder_constraints.cpp#L202), [`BindFrom`](../../src/planner/binder.cpp#L1125), [`BindFunctionCall`](../../src/planner/binder.cpp#L722), [`BindInsert`](../../src/planner/binder.cpp#L2116), [`BindLocalColumn`](../../src/planner/binder.cpp#L248), [`BindNested`](../../src/planner/binder.cpp#L352), [`BindOuterColumn`](../../src/planner/binder.cpp#L309), [`BindPlainSelect`](../../src/planner/binder.cpp#L1733), [`BindScalarFunction`](../../src/planner/binder.cpp#L511), [`BindSelect`](../../src/planner/binder.cpp#L1681), [`BindSetOperation`](../../src/planner/binder.cpp#L1698), [`BindStatement`](../../src/planner/binder.cpp#L2578), [`BindSubquery`](../../src/planner/binder.cpp#L759), [`BindTransaction`](../../src/planner/binder.cpp#L2572), [`BindUpdate`](../../src/planner/binder.cpp#L2220), [`BindView`](../../src/planner/binder_constraints.cpp#L294), [`BindViewAlone`](../../src/planner/binder_constraints.cpp#L366), [`BindWindowFunction`](../../src/planner/binder_window.cpp#L130), [`BindWriteRules`](../../src/planner/binder_constraints.cpp#L113), [`CheckNameIsFree`](../../src/planner/binder.cpp#L371), [`CheckNoViewUses`](../../src/planner/binder_constraints.cpp#L383), [`CheckViews`](../../src/planner/binder_constraints.cpp#L373), [`CollectBoundColumns`](../../src/planner/binder.cpp#L1380), [`CollectEqualities`](../../src/planner/binder.cpp#L1223), [`CollectRanges`](../../src/planner/binder.cpp#L1247), [`CollectReferencedColumns`](../../src/planner/binder.cpp#L1444), [`CommonType`](../../src/planner/binder.cpp#L177), [`ConstantInteger`](../../src/planner/binder.cpp#L230), [`Contains`](../../src/planner/binder.cpp#L448), [`ContainsAggregate`](../../src/planner/binder.h#L265), [`ConvertLiteral`](../../src/planner/binder.cpp#L130), [`DescribeAggregate`](../../src/planner/binder.cpp#L639), [`DescribeWindowFunction`](../../src/planner/binder_window.cpp#L56), [`ExtractJoinKeys`](../../src/planner/binder.cpp#L1650), [`IsComparisonOp`](../../src/planner/binder.cpp#L211), [`IsGroupingKey`](../../src/planner/binder.cpp#L505), [`IsLogicalOp`](../../src/planner/binder.cpp#L226), [`IsRowIndependent`](../../src/planner/binder.cpp#L147), [`JoinSideOf`](../../src/planner/binder.cpp#L1631), [`Make`](../../src/planner/binder.h#L320), [`OwnColumn`](../../src/planner/binder.cpp#L423), [`ResolveOutputReference`](../../src/planner/binder.cpp#L83), [`ResolveTable`](../../src/planner/binder.cpp#L61), [`ResolveWritableTable`](../../src/planner/binder.cpp#L73), [`ScopeWidth`](../../src/planner/binder.cpp#L1215), [`SortIsRedundant`](../../src/planner/binder.cpp#L1344), [`SwapState`](../../src/planner/binder.cpp#L342), [`TryIndexScan`](../../src/planner/binder.cpp#L1527), [`TryOrderedIndexScan`](../../src/planner/binder.cpp#L1313)

**`BPlusTree`** ([b_plus_tree.cpp](reference/src/index/b_plus_tree.cpp.md), [b_plus_tree.h](reference/src/index/b_plus_tree.h.md)): [`Begin`](../../src/index/b_plus_tree.cpp#L736), [`BPlusTree`](../../src/index/b_plus_tree.h#L101), [`CountEntries`](../../src/index/b_plus_tree.cpp#L945), [`CountPages`](../../src/index/b_plus_tree.cpp#L953), [`Create`](../../src/index/b_plus_tree.cpp#L210), [`DescendToLeaf`](../../src/index/b_plus_tree.cpp#L263), [`End`](../../src/index/b_plus_tree.h#L127), [`FindLeaf`](../../src/index/b_plus_tree.cpp#L310), [`Height`](../../src/index/b_plus_tree.cpp#L932), [`Insert`](../../src/index/b_plus_tree.cpp#L335), [`InsertIntoParent`](../../src/index/b_plus_tree.cpp#L490), [`key_schema`](../../src/index/b_plus_tree.h#L147), [`Last`](../../src/index/b_plus_tree.cpp#L742), [`LeafFillFactor`](../../src/index/b_plus_tree.cpp#L978), [`LeftmostLeaf`](../../src/index/b_plus_tree.cpp#L283), [`LogAndStamp`](../../src/index/b_plus_tree.cpp#L91), [`Lookup`](../../src/index/b_plus_tree.cpp#L299), [`Open`](../../src/index/b_plus_tree.cpp#L223), [`operator=`](../../src/index/b_plus_tree.h#L109), [`PageIds`](../../src/index/b_plus_tree.cpp#L958), [`pool`](../../src/index/b_plus_tree.h#L148), [`Rebalance`](../../src/index/b_plus_tree.cpp#L608), [`RedoIndexRecord`](../../src/index/b_plus_tree.cpp#L68), [`Remove`](../../src/index/b_plus_tree.cpp#L554), [`root_page_id`](../../src/index/b_plus_tree.h#L144), [`Seek`](../../src/index/b_plus_tree.cpp#L798), [`SeekLast`](../../src/index/b_plus_tree.cpp#L764), [`set_log`](../../src/index/b_plus_tree.h#L138), [`set_rightmost_split_heuristic`](../../src/index/b_plus_tree.h#L132), [`set_txn`](../../src/index/b_plus_tree.h#L139), [`SplitLeafAndInsert`](../../src/index/b_plus_tree.cpp#L409), [`StepDown`](../../src/index/b_plus_tree.cpp#L233), [`Validate`](../../src/index/b_plus_tree.cpp#L993), [`ValidateSubtree`](../../src/index/b_plus_tree.cpp#L1035)

**`BufferPoolManager`** ([buffer_pool_manager.cpp](reference/src/buffer/buffer_pool_manager.cpp.md), [buffer_pool_manager.h](reference/src/buffer/buffer_pool_manager.h.md)): [`AllowUnpinnedReads`](../../src/buffer/buffer_pool_manager.cpp#L409), [`BufferPoolManager`](../../src/buffer/buffer_pool_manager.h#L118), [`Create`](../../src/buffer/buffer_pool_manager.cpp#L344), [`DeletePage`](../../src/buffer/buffer_pool_manager.cpp#L504), [`DeletePageAfter`](../../src/buffer/buffer_pool_manager.cpp#L469), [`FetchPage`](../../src/buffer/buffer_pool_manager.cpp#L399), [`FetchPageRead`](../../src/buffer/buffer_pool_manager.cpp#L439), [`FetchPageWrite`](../../src/buffer/buffer_pool_manager.cpp#L444), [`FlushAll`](../../src/buffer/buffer_pool_manager.cpp#L464), [`FlushPage`](../../src/buffer/buffer_pool_manager.cpp#L460), [`NewPage`](../../src/buffer/buffer_pool_manager.cpp#L449), [`num_frames`](../../src/buffer/buffer_pool_manager.h#L185), [`num_shards`](../../src/buffer/buffer_pool_manager.h#L184), [`operator=`](../../src/buffer/buffer_pool_manager.h#L119), [`pinned_count`](../../src/buffer/buffer_pool_manager.cpp#L529), [`ReclaimDeletedPages`](../../src/buffer/buffer_pool_manager.cpp#L479), [`set_log`](../../src/buffer/buffer_pool_manager.cpp#L509), [`ShardFor`](../../src/buffer/buffer_pool_manager.cpp#L395), [`stats`](../../src/buffer/buffer_pool_manager.cpp#L514), [`TryReadUnpinned`](../../src/buffer/buffer_pool_manager.h#L133), [`UnpinFrame`](../../src/buffer/buffer_pool_manager.cpp#L456), [`UnpinnedBucket`](../../src/buffer/buffer_pool_manager.cpp#L404), [`~BufferPoolManager`](../../src/buffer/buffer_pool_manager.cpp#L389)

**`BufferPoolShard`** ([buffer_pool_manager.cpp](reference/src/buffer/buffer_pool_manager.cpp.md), [buffer_pool_manager.h](reference/src/buffer/buffer_pool_manager.h.md)): [`AdoptNewPage`](../../src/buffer/buffer_pool_manager.cpp#L242), [`BufferPoolShard`](../../src/buffer/buffer_pool_manager.cpp#L64), [`Evict`](../../src/buffer/buffer_pool_manager.cpp#L281), [`FetchPage`](../../src/buffer/buffer_pool_manager.cpp#L144), [`FlushAll`](../../src/buffer/buffer_pool_manager.cpp#L269), [`FlushFrameLocked`](../../src/buffer/buffer_pool_manager.cpp#L86), [`FlushPage`](../../src/buffer/buffer_pool_manager.cpp#L257), [`PickVictim`](../../src/buffer/buffer_pool_manager.cpp#L121), [`pinned_count`](../../src/buffer/buffer_pool_manager.cpp#L320), [`set_log`](../../src/buffer/buffer_pool_manager.h#L86), [`stats`](../../src/buffer/buffer_pool_manager.cpp#L308), [`UnpinPage`](../../src/buffer/buffer_pool_manager.cpp#L247)

**`BufferPoolStats`** ([buffer_pool_manager.h](reference/src/buffer/buffer_pool_manager.h.md)): [`hit_rate`](../../src/buffer/buffer_pool_manager.h#L48)

**`Catalog`** ([catalog.cpp](reference/src/catalog/catalog.cpp.md), [catalog.h](reference/src/catalog/catalog.h.md)): [`AddMissingSystemTables`](../../src/catalog/catalog.cpp#L189), [`AttachLog`](../../src/catalog/catalog.cpp#L643), [`Bootstrap`](../../src/catalog/catalog.cpp#L163), [`Catalog`](../../src/catalog/catalog.h#L241), [`CatalogTxn`](../../src/catalog/catalog.cpp#L377), [`Checkpoint`](../../src/catalog/catalog.cpp#L889), [`CreateIndex`](../../src/catalog/catalog.cpp#L606), [`CreateTable`](../../src/catalog/catalog.cpp#L738), [`CreateView`](../../src/catalog/catalog.cpp#L561), [`DeleteRows`](../../src/catalog/catalog.cpp#L671), [`DropIndex`](../../src/catalog/catalog.cpp#L697), [`DropIndexLocked`](../../src/catalog/catalog.cpp#L688), [`DropTable`](../../src/catalog/catalog.cpp#L826), [`DropView`](../../src/catalog/catalog.cpp#L582), [`FindUniqueIndex`](../../src/catalog/catalog.cpp#L550), [`FreeTablePages`](../../src/catalog/catalog.cpp#L721), [`GetIndex`](../../src/catalog/catalog.cpp#L651), [`GetTable`](../../src/catalog/catalog.cpp#L865), [`GetTableIndexes`](../../src/catalog/catalog.cpp#L663), [`GetView`](../../src/catalog/catalog.cpp#L593), [`Load`](../../src/catalog/catalog.cpp#L222), [`LoadConstraints`](../../src/catalog/catalog.cpp#L434), [`LoadIndexes`](../../src/catalog/catalog.cpp#L398), [`LoadViews`](../../src/catalog/catalog.cpp#L482), [`Open`](../../src/catalog/catalog.cpp#L143), [`operator=`](../../src/catalog/catalog.h#L160), [`ReferencesTo`](../../src/catalog/catalog.cpp#L540), [`Reload`](../../src/catalog/catalog.cpp#L708), [`RenameColumns`](../../src/catalog/catalog.cpp#L811), [`RenameTable`](../../src/catalog/catalog.cpp#L787), [`SetConstraints`](../../src/catalog/catalog.cpp#L502), [`table_count`](../../src/catalog/catalog.cpp#L885), [`TableNames`](../../src/catalog/catalog.cpp#L877), [`version`](../../src/catalog/catalog.h#L225), [`Views`](../../src/catalog/catalog.cpp#L598), [`WriteColumnRows`](../../src/catalog/catalog.cpp#L352), [`WriteIndexRow`](../../src/catalog/catalog.cpp#L381), [`WriteTableRow`](../../src/catalog/catalog.cpp#L340)

**`ClockReplacer`** ([clock_replacer.cpp](reference/src/buffer/replacer/clock_replacer.cpp.md), [clock_replacer.h](reference/src/buffer/replacer/clock_replacer.h.md)): [`ClockReplacer`](../../src/buffer/replacer/clock_replacer.cpp#L7), [`Evict`](../../src/buffer/replacer/clock_replacer.cpp#L26), [`Name`](../../src/buffer/replacer/clock_replacer.h#L28), [`RecordAccess`](../../src/buffer/replacer/clock_replacer.cpp#L9), [`Remove`](../../src/buffer/replacer/clock_replacer.cpp#L49), [`SetEvictable`](../../src/buffer/replacer/clock_replacer.cpp#L18), [`Size`](../../src/buffer/replacer/clock_replacer.h#L27)

**`Column`** ([schema.h](reference/src/catalog/schema.h.md)): [`Fixed`](../../src/catalog/schema.h#L29), [`Varchar`](../../src/catalog/schema.h#L32)

**`Connection`** ([database.cpp](reference/src/api/database.cpp.md), [database.h](reference/src/api/database.h.md)): [`AbortTransaction`](../../src/api/database.cpp#L194), [`Begin`](../../src/api/database.cpp#L102), [`BeginLocked`](../../src/api/database.cpp#L127), [`CheckOpen`](../../src/api/database.cpp#L97), [`Commit`](../../src/api/database.cpp#L108), [`CommitLocked`](../../src/api/database.cpp#L135), [`CommitTransaction`](../../src/api/database.cpp#L149), [`Connection`](../../src/api/database.h#L105), [`Execute`](../../src/api/database.cpp#L120), [`ExecuteLocked`](../../src/api/database.cpp#L256), [`Explain`](../../src/api/database.cpp#L312), [`in_transaction`](../../src/api/database.h#L101), [`LockTable`](../../src/api/database.cpp#L203), [`operator=`](../../src/api/database.h#L87), [`Rollback`](../../src/api/database.cpp#L114), [`RollbackLocked`](../../src/api/database.cpp#L142), [`RunStatement`](../../src/api/database.cpp#L211), [`UndoTo`](../../src/api/database.cpp#L172), [`~Connection`](../../src/api/database.cpp#L86)

**`ConstSlottedPage`** ([slotted_page.cpp](reference/src/storage/page/slotted_page.cpp.md), [slotted_page.h](reference/src/storage/page/slotted_page.h.md)): [`ConstSlottedPage`](../../src/storage/page/slotted_page.h#L71), [`ContiguousFreeSpace`](../../src/storage/page/slotted_page.cpp#L69), [`Forward`](../../src/storage/page/slotted_page.cpp#L57), [`FragmentedBytes`](../../src/storage/page/slotted_page.cpp#L82), [`free_ptr`](../../src/storage/page/slotted_page.h#L74), [`FreeSpaceForNewTuple`](../../src/storage/page/slotted_page.cpp#L75), [`Get`](../../src/storage/page/slotted_page.cpp#L43), [`Length`](../../src/storage/page/slotted_page.cpp#L38), [`LiveCount`](../../src/storage/page/slotted_page.cpp#L93), [`next_page`](../../src/storage/page/slotted_page.h#L75), [`raw`](../../src/storage/page/slotted_page.h#L98), [`slot_count`](../../src/storage/page/slotted_page.h#L73), [`SlotAt`](../../src/storage/page/slotted_page.h#L101), [`State`](../../src/storage/page/slotted_page.cpp#L32), [`Validate`](../../src/storage/page/slotted_page.cpp#L103)

**`CostModel`** ([cost_model.cpp](reference/src/planner/cost_model.cpp.md)): [`Gather`](../../src/planner/cost_model.cpp#L92), [`IndexScan`](../../src/planner/cost_model.cpp#L24), [`SequentialScan`](../../src/planner/cost_model.cpp#L15), [`Sort`](../../src/planner/cost_model.cpp#L81)

**`Database`** ([database.cpp](reference/src/api/database.cpp.md), [database.h](reference/src/api/database.h.md)): [`Close`](../../src/api/database.cpp#L44), [`Connect`](../../src/api/database.cpp#L77), [`Database`](../../src/api/database.h#L55), [`engine`](../../src/api/database.h#L69), [`next_txn_id`](../../src/api/database.h#L70), [`Open`](../../src/api/database.cpp#L13), [`operator=`](../../src/api/database.h#L56), [`~Database`](../../src/api/database.cpp#L33)

**`DatabaseHeader`** ([database_header.cpp](reference/src/storage/disk/database_header.cpp.md), [database_header.h](reference/src/storage/disk/database_header.h.md)): [`clean_shutdown`](../../src/storage/disk/database_header.h#L56), [`DecodeFromPage`](../../src/storage/disk/database_header.cpp#L71), [`EncodeToPage`](../../src/storage/disk/database_header.cpp#L48), [`GenerateUuid`](../../src/storage/disk/database_header.cpp#L34), [`set_clean_shutdown`](../../src/storage/disk/database_header.h#L59), [`SlotFor`](../../src/storage/disk/database_header.h#L64)

**`DerivedExecutor`** ([executor.cpp](reference/src/execution/executor.cpp.md)): [`DerivedExecutor`](../../src/execution/executor.cpp#L1144), [`Init`](../../src/execution/executor.cpp#L1147), [`Next`](../../src/execution/executor.cpp#L1149), [`output_names`](../../src/execution/executor.cpp#L1155)

**`detail`** ([status.cpp](reference/src/common/status.cpp.md)): [`FailCheck`](../../src/common/status.cpp#L82)

**`DiskManager`** ([disk_manager.cpp](reference/src/storage/disk/disk_manager.cpp.md), [disk_manager.h](reference/src/storage/disk/disk_manager.h.md)): [`AllocatePage`](../../src/storage/disk/disk_manager.cpp#L261), [`Checkpoint`](../../src/storage/disk/disk_manager.cpp#L363), [`Close`](../../src/storage/disk/disk_manager.cpp#L374), [`CountFreeList`](../../src/storage/disk/disk_manager.cpp#L408), [`CreateNew`](../../src/storage/disk/disk_manager.cpp#L76), [`DeallocatePage`](../../src/storage/disk/disk_manager.cpp#L311), [`DiskManager`](../../src/storage/disk/disk_manager.h#L49), [`EnsurePageCount`](../../src/storage/disk/disk_manager.cpp#L299), [`ExtendFileLocked`](../../src/storage/disk/disk_manager.cpp#L215), [`header`](../../src/storage/disk/disk_manager.h#L102), [`LoadExisting`](../../src/storage/disk/disk_manager.cpp#L105), [`mutable_header`](../../src/storage/disk/disk_manager.h#L105), [`Open`](../../src/storage/disk/disk_manager.cpp#L34), [`opened_cleanly`](../../src/storage/disk/disk_manager.h#L115), [`operator=`](../../src/storage/disk/disk_manager.h#L50), [`page_count`](../../src/storage/disk/disk_manager.cpp#L388), [`ReadPage`](../../src/storage/disk/disk_manager.cpp#L182), [`ReadPageUnchecked`](../../src/storage/disk/disk_manager.cpp#L172), [`set_clean_on_close`](../../src/storage/disk/disk_manager.h#L111), [`stats`](../../src/storage/disk/disk_manager.cpp#L393), [`Sync`](../../src/storage/disk/disk_manager.cpp#L368), [`WriteHeaderLocked`](../../src/storage/disk/disk_manager.cpp#L346), [`WritePage`](../../src/storage/disk/disk_manager.cpp#L198), [`~DiskManager`](../../src/storage/disk/disk_manager.cpp#L26)

**`DistinctExecutor`** ([executor.cpp](reference/src/execution/executor.cpp.md)): [`DistinctExecutor`](../../src/execution/executor.cpp#L1116), [`Init`](../../src/execution/executor.cpp#L1118), [`Next`](../../src/execution/executor.cpp#L1120), [`output_names`](../../src/execution/executor.cpp#L1131)

**`Engine`** ([engine.cpp](reference/src/engine/engine.cpp.md), [engine.h](reference/src/engine/engine.h.md)): [`catalog`](../../src/engine/engine.h#L62), [`Close`](../../src/engine/engine.cpp#L217), [`disk`](../../src/engine/engine.h#L59), [`Engine`](../../src/engine/engine.h#L98), [`Fail`](../../src/engine/engine.cpp#L191), [`failure`](../../src/engine/engine.cpp#L197), [`FreeStorage`](../../src/engine/engine.cpp#L161), [`log`](../../src/engine/engine.h#L61), [`next_txn_id`](../../src/engine/engine.h#L68), [`Open`](../../src/engine/engine.cpp#L11), [`operator=`](../../src/engine/engine.h#L57), [`pool`](../../src/engine/engine.h#L60), [`recovery`](../../src/engine/engine.h#L63), [`set_next_txn_id`](../../src/engine/engine.h#L69), [`TrimLog`](../../src/engine/engine.cpp#L179), [`UndoIndexRecord`](../../src/engine/engine.cpp#L128), [`~Engine`](../../src/engine/engine.cpp#L206)

**`Executor`** ([executor.h](reference/src/execution/executor.h.md)): [`Init`](../../src/execution/executor.h#L106), [`Next`](../../src/execution/executor.h#L109), [`output_names`](../../src/execution/executor.h#L117), [`TakeBack`](../../src/execution/executor.h#L114), [`~Executor`](../../src/execution/executor.h#L102)

**`ExpressionEvaluator`** ([expression_evaluator.cpp](reference/src/execution/expression_evaluator.cpp.md), [expression_evaluator.h](reference/src/execution/expression_evaluator.h.md)): [`CompareValues`](../../src/execution/expression_evaluator.cpp#L172), [`Evaluate`](../../src/execution/expression_evaluator.cpp#L199), [`EvaluatePredicate`](../../src/execution/expression_evaluator.cpp#L193), [`MatchesLike`](../../src/execution/expression_evaluator.cpp#L133), [`Passes`](../../src/execution/expression_evaluator.h#L103)

**`fault`** ([fault_injection.cpp](reference/src/storage/disk/fault_injection.cpp.md)): [`Current`](../../src/storage/disk/fault_injection.cpp#L12), [`Install`](../../src/storage/disk/fault_injection.cpp#L13), [`OnWrite`](../../src/storage/disk/fault_injection.cpp#L15)

**`FileHandle`** ([file_handle.h](reference/src/storage/disk/file_handle.h.md), [file_handle_posix.cpp](reference/src/storage/disk/file_handle_posix.cpp.md)): [`Close`](../../src/storage/disk/file_handle_posix.cpp#L247), [`FileHandle`](../../src/storage/disk/file_handle.h#L54), [`IsOpen`](../../src/storage/disk/file_handle_posix.cpp#L79), [`Open`](../../src/storage/disk/file_handle_posix.cpp#L81), [`operator=`](../../src/storage/disk/file_handle_posix.cpp#L70), [`path`](../../src/storage/disk/file_handle.h#L96), [`Preallocate`](../../src/storage/disk/file_handle_posix.cpp#L192), [`ReadAt`](../../src/storage/disk/file_handle_posix.cpp#L114), [`SetReadAhead`](../../src/storage/disk/file_handle_posix.cpp#L220), [`Size`](../../src/storage/disk/file_handle_posix.cpp#L240), [`Sync`](../../src/storage/disk/file_handle_posix.cpp#L161), [`SyncDirectory`](../../src/storage/disk/file_handle_posix.cpp#L254), [`Truncate`](../../src/storage/disk/file_handle_posix.cpp#L232), [`TryLock`](../../src/storage/disk/file_handle_posix.cpp#L105), [`WriteAt`](../../src/storage/disk/file_handle_posix.cpp#L133), [`~FileHandle`](../../src/storage/disk/file_handle_posix.cpp#L63)

**`FilterExecutor`** ([executor.cpp](reference/src/execution/executor.cpp.md)): [`FilterExecutor`](../../src/execution/executor.cpp#L406), [`Init`](../../src/execution/executor.cpp#L415), [`Next`](../../src/execution/executor.cpp#L417), [`output_names`](../../src/execution/executor.cpp#L442), [`TakeBack`](../../src/execution/executor.cpp#L440)

**`Fixture`** ([btree_bench.cpp](reference/benchmarks/micro/btree_bench.cpp.md), [btree_concurrency_bench.cpp](reference/benchmarks/micro/btree_concurrency_bench.cpp.md), [table_heap_bench.cpp](reference/benchmarks/micro/table_heap_bench.cpp.md)): [`Fixture`](../../benchmarks/micro/btree_bench.cpp#L27), [`Fixture`](../../benchmarks/micro/btree_concurrency_bench.cpp#L36), [`Fixture`](../../benchmarks/micro/table_heap_bench.cpp#L28), [`Key`](../../benchmarks/micro/btree_bench.cpp#L47), [`Key`](../../benchmarks/micro/btree_concurrency_bench.cpp#L60), [`~Fixture`](../../benchmarks/micro/btree_bench.cpp#L41), [`~Fixture`](../../benchmarks/micro/btree_concurrency_bench.cpp#L54), [`~Fixture`](../../benchmarks/micro/table_heap_bench.cpp#L49)

**`Frame`** ([frame.h](reference/src/buffer/frame.h.md)): [`Frame`](../../src/buffer/frame.h#L54), [`operator=`](../../src/buffer/frame.h#L56), [`StopUnpinnedReads`](../../src/buffer/frame.h#L59)

**`HashJoinExecutor`** ([executor.cpp](reference/src/execution/executor.cpp.md)): [`Combine`](../../src/execution/executor.cpp#L895), [`CountTerms`](../../src/execution/executor.cpp#L875), [`EmitUnmatchedRight`](../../src/execution/executor.cpp#L919), [`HashJoinExecutor`](../../src/execution/executor.cpp#L772), [`Init`](../../src/execution/executor.cpp#L780), [`MakeKey`](../../src/execution/executor.cpp#L885), [`Next`](../../src/execution/executor.cpp#L816), [`output_names`](../../src/execution/executor.cpp#L871), [`PadLeft`](../../src/execution/executor.cpp#L942), [`PadRight`](../../src/execution/executor.cpp#L908)

**`IndexIterator`** ([b_plus_tree.cpp](reference/src/index/b_plus_tree.cpp.md), [b_plus_tree.h](reference/src/index/b_plus_tree.h.md)): [`AtEnd`](../../src/index/b_plus_tree.h#L47), [`CheckIsLeaf`](../../src/index/b_plus_tree.cpp#L825), [`IndexIterator`](../../src/index/b_plus_tree.h#L45), [`key`](../../src/index/b_plus_tree.h#L48), [`Materialize`](../../src/index/b_plus_tree.cpp#L833), [`MaterializeBackward`](../../src/index/b_plus_tree.cpp#L884), [`operator!=`](../../src/index/b_plus_tree.h#L63), [`operator++`](../../src/index/b_plus_tree.cpp#L921), [`operator--`](../../src/index/b_plus_tree.cpp#L856), [`operator==`](../../src/index/b_plus_tree.h#L60), [`rid`](../../src/index/b_plus_tree.h#L49), [`status`](../../src/index/b_plus_tree.h#L50)

**`IndexScanExecutor`** ([executor.cpp](reference/src/execution/executor.cpp.md)): [`Collect`](../../src/execution/executor.cpp#L341), [`CollectDescending`](../../src/execution/executor.cpp#L315), [`ComparePrefix`](../../src/execution/executor.cpp#L372), [`current_rid`](../../src/execution/executor.cpp#L253), [`EncodePartial`](../../src/execution/executor.cpp#L354), [`IndexScanExecutor`](../../src/execution/executor.cpp#L133), [`Init`](../../src/execution/executor.cpp#L140), [`Next`](../../src/execution/executor.cpp#L255), [`output_names`](../../src/execution/executor.cpp#L311), [`PastPrefix`](../../src/execution/executor.cpp#L379)

**`InternalPage`** ([b_plus_tree_page.cpp](reference/src/index/b_plus_tree_page.cpp.md), [b_plus_tree_page.h](reference/src/index/b_plus_tree_page.h.md)): [`Initialize`](../../src/index/b_plus_tree_page.cpp#L209), [`InitRoot`](../../src/index/b_plus_tree_page.cpp#L214), [`InsertChild`](../../src/index/b_plus_tree_page.cpp#L222), [`InternalPage`](../../src/index/b_plus_tree_page.h#L155), [`LoadAll`](../../src/index/b_plus_tree_page.cpp#L262), [`RemoveAt`](../../src/index/b_plus_tree_page.cpp#L249)

**`InternalView`** ([b_plus_tree_page.cpp](reference/src/index/b_plus_tree_page.cpp.md), [b_plus_tree_page.h](reference/src/index/b_plus_tree_page.h.md)): [`child_count`](../../src/index/b_plus_tree_page.h#L135), [`ChildAt`](../../src/index/b_plus_tree_page.cpp#L161), [`ExtractAll`](../../src/index/b_plus_tree_page.cpp#L190), [`FindChildIndex`](../../src/index/b_plus_tree_page.cpp#L166), [`FreeBytes`](../../src/index/b_plus_tree_page.cpp#L184), [`InternalView`](../../src/index/b_plus_tree_page.h#L132), [`IsUnderfull`](../../src/index/b_plus_tree_page.h#L144), [`KeyAt`](../../src/index/b_plus_tree_page.cpp#L155), [`UsedBytes`](../../src/index/b_plus_tree_page.cpp#L181)

**`KeySchema`** ([key_codec.cpp](reference/src/index/key_codec.cpp.md), [key_codec.h](reference/src/index/key_codec.h.md)): [`column_count`](../../src/index/key_codec.h#L86), [`columns`](../../src/index/key_codec.h#L85), [`Create`](../../src/index/key_codec.cpp#L68), [`KeySchema`](../../src/index/key_codec.h#L89)

**`KeySet`** ([executor.cpp](reference/src/execution/executor.cpp.md)): [`Add`](../../src/execution/executor.cpp#L1601), [`entries`](../../src/execution/executor.cpp#L1627), [`Find`](../../src/execution/executor.cpp#L1612), [`Own`](../../src/execution/executor.cpp#L1630), [`TextOf`](../../src/execution/executor.cpp#L1619)

**`LeafPage`** ([b_plus_tree_page.cpp](reference/src/index/b_plus_tree_page.cpp.md), [b_plus_tree_page.h](reference/src/index/b_plus_tree_page.h.md)): [`Initialize`](../../src/index/b_plus_tree_page.cpp#L90), [`Insert`](../../src/index/b_plus_tree_page.cpp#L94), [`LeafPage`](../../src/index/b_plus_tree_page.h#L109), [`LoadAll`](../../src/index/b_plus_tree_page.cpp#L138), [`RemoveAt`](../../src/index/b_plus_tree_page.cpp#L123), [`set_next_page`](../../src/index/b_plus_tree_page.h#L120), [`set_prev_page`](../../src/index/b_plus_tree_page.h#L121)

**`LeafView`** ([b_plus_tree_page.cpp](reference/src/index/b_plus_tree_page.cpp.md), [b_plus_tree_page.h](reference/src/index/b_plus_tree_page.h.md)): [`ExtractAll`](../../src/index/b_plus_tree_page.cpp#L76), [`Find`](../../src/index/b_plus_tree_page.cpp#L62), [`FreeBytes`](../../src/index/b_plus_tree_page.cpp#L71), [`IsUnderfull`](../../src/index/b_plus_tree_page.h#L100), [`KeyAt`](../../src/index/b_plus_tree_page.cpp#L37), [`LeafView`](../../src/index/b_plus_tree_page.h#L88), [`LowerBound`](../../src/index/b_plus_tree_page.cpp#L48), [`RidAt`](../../src/index/b_plus_tree_page.cpp#L43), [`UsedBytes`](../../src/index/b_plus_tree_page.cpp#L68)

**`Lexer`** ([lexer.cpp](reference/src/parser/lexer.cpp.md), [lexer.h](reference/src/parser/lexer.h.md)): [`Advance`](../../src/parser/lexer.cpp#L128), [`Describe`](../../src/parser/lexer.cpp#L329), [`Lexer`](../../src/parser/lexer.h#L19), [`LexIdentifierOrKeyword`](../../src/parser/lexer.cpp#L174), [`LexNumber`](../../src/parser/lexer.cpp#L184), [`LexString`](../../src/parser/lexer.cpp#L212), [`Make`](../../src/parser/lexer.cpp#L139), [`Next`](../../src/parser/lexer.cpp#L260), [`Peek`](../../src/parser/lexer.h#L36), [`SkipWhitespaceAndComments`](../../src/parser/lexer.cpp#L149), [`Tokenize`](../../src/parser/lexer.cpp#L315)

**`LimitExecutor`** ([executor.cpp](reference/src/execution/executor.cpp.md)): [`Init`](../../src/execution/executor.cpp#L527), [`LimitExecutor`](../../src/execution/executor.cpp#L524), [`Next`](../../src/execution/executor.cpp#L529), [`output_names`](../../src/execution/executor.cpp#L543)

**`LockManager`** ([lock_manager.cpp](reference/src/concurrency/lock_manager.cpp.md), [lock_manager.h](reference/src/concurrency/lock_manager.h.md)): [`Acquire`](../../src/concurrency/lock_manager.cpp#L128), [`BuildWaitsForGraph`](../../src/concurrency/lock_manager.cpp#L268), [`CanGrant`](../../src/concurrency/lock_manager.cpp#L101), [`deadlocks_broken`](../../src/concurrency/lock_manager.h#L98), [`DetectAndBreakOnce`](../../src/concurrency/lock_manager.cpp#L326), [`FindCycleVictim`](../../src/concurrency/lock_manager.cpp#L284), [`ForEachQueue`](../../src/concurrency/lock_manager.cpp#L255), [`GetRowQueue`](../../src/concurrency/lock_manager.cpp#L89), [`GetTableQueue`](../../src/concurrency/lock_manager.cpp#L26), [`LockManager`](../../src/concurrency/lock_manager.h#L51), [`LockRow`](../../src/concurrency/lock_manager.cpp#L413), [`LockTable`](../../src/concurrency/lock_manager.cpp#L366), [`MoveReadersToQueue`](../../src/concurrency/lock_manager.cpp#L71), [`Release`](../../src/concurrency/lock_manager.cpp#L241), [`ReleaseAll`](../../src/concurrency/lock_manager.cpp#L454), [`ReleaseTable`](../../src/concurrency/lock_manager.cpp#L393), [`row_queue_count`](../../src/concurrency/lock_manager.cpp#L470), [`StartDeadlockDetection`](../../src/concurrency/lock_manager.cpp#L348), [`StopDeadlockDetection`](../../src/concurrency/lock_manager.cpp#L361), [`table_queue_count`](../../src/concurrency/lock_manager.cpp#L466), [`TryLockRow`](../../src/concurrency/lock_manager.cpp#L433), [`TryShareWithoutQueue`](../../src/concurrency/lock_manager.cpp#L47), [`UnlockRow`](../../src/concurrency/lock_manager.cpp#L447), [`UnlockTable`](../../src/concurrency/lock_manager.cpp#L404), [`UpdateStrong`](../../src/concurrency/lock_manager.cpp#L82), [`waiter_count`](../../src/concurrency/lock_manager.cpp#L474)

**`LogFlushInterface`** ([log_flush_interface.h](reference/src/buffer/log_flush_interface.h.md)): [`EnsureFlushed`](../../src/buffer/log_flush_interface.h#L23), [`GetFlushedLsn`](../../src/buffer/log_flush_interface.h#L19), [`~LogFlushInterface`](../../src/buffer/log_flush_interface.h#L16)

**`LogicalAggregate`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalAggregate`](../../src/planner/logical_plan.h#L142)

**`LogicalAlterTable`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalAlterTable`](../../src/planner/logical_plan.h#L308)

**`LogicalCreateIndex`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalCreateIndex`](../../src/planner/logical_plan.h#L276)

**`LogicalCreateTable`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalCreateTable`](../../src/planner/logical_plan.h#L251)

**`LogicalCreateView`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalCreateView`](../../src/planner/logical_plan.h#L290)

**`LogicalDelete`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalDelete`](../../src/planner/logical_plan.h#L246)

**`LogicalDerived`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalDerived`](../../src/planner/logical_plan.h#L206)

**`LogicalDistinct`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalDistinct`](../../src/planner/logical_plan.h#L200)

**`LogicalDropIndex`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalDropIndex`](../../src/planner/logical_plan.h#L285)

**`LogicalDropTable`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalDropTable`](../../src/planner/logical_plan.h#L271)

**`LogicalDropView`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalDropView`](../../src/planner/logical_plan.h#L297)

**`LogicalFilter`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalFilter`](../../src/planner/logical_plan.h#L118)

**`LogicalGet`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalGet`](../../src/planner/logical_plan.h#L40)

**`LogicalIndexScan`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`is_range`](../../src/planner/logical_plan.h#L97), [`LogicalIndexScan`](../../src/planner/logical_plan.h#L79)

**`LogicalInsert`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`from_select`](../../src/planner/logical_plan.h#L235), [`LogicalInsert`](../../src/planner/logical_plan.h#L219)

**`LogicalJoin`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`can_hash`](../../src/planner/logical_plan.h#L69), [`LogicalJoin`](../../src/planner/logical_plan.h#L53)

**`LogicalLimit`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalLimit`](../../src/planner/logical_plan.h#L194)

**`LogicalOp`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalOp`](../../src/planner/logical_plan.h#L34), [`~LogicalOp`](../../src/planner/logical_plan.h#L35)

**`LogicalProjection`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalProjection`](../../src/planner/logical_plan.h#L123)

**`LogicalSetOp`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalSetOp`](../../src/planner/logical_plan.h#L211)

**`LogicalSort`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalSort`](../../src/planner/logical_plan.h#L156)

**`LogicalTransaction`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalTransaction`](../../src/planner/logical_plan.h#L325)

**`LogicalUpdate`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalUpdate`](../../src/planner/logical_plan.h#L239)

**`LogicalWindow`** ([logical_plan.h](reference/src/planner/logical_plan.h.md)): [`LogicalWindow`](../../src/planner/logical_plan.h#L172)

**`LogManager`** ([log_manager.cpp](reference/src/recovery/log_manager.cpp.md), [log_manager.h](reference/src/recovery/log_manager.h.md)): [`Append`](../../src/recovery/log_manager.cpp#L133), [`Close`](../../src/recovery/log_manager.cpp#L346), [`EnsureFlushed`](../../src/recovery/log_manager.h#L90), [`FindEndOfRecords`](../../src/recovery/log_manager.cpp#L90), [`Flush`](../../src/recovery/log_manager.cpp#L247), [`FlushAll`](../../src/recovery/log_manager.cpp#L253), [`FlushLocked`](../../src/recovery/log_manager.cpp#L165), [`FlushToOffset`](../../src/recovery/log_manager.cpp#L206), [`GetFlushedLsn`](../../src/recovery/log_manager.h#L87), [`LogManager`](../../src/recovery/log_manager.h#L72), [`next_lsn`](../../src/recovery/log_manager.h#L92), [`Open`](../../src/recovery/log_manager.cpp#L13), [`operator=`](../../src/recovery/log_manager.h#L73), [`origin`](../../src/recovery/log_manager.h#L110), [`ReadFrom`](../../src/recovery/log_manager.cpp#L287), [`Reset`](../../src/recovery/log_manager.cpp#L312), [`size_bytes`](../../src/recovery/log_manager.h#L109), [`stats`](../../src/recovery/log_manager.cpp#L360), [`TrimTornTail`](../../src/recovery/log_manager.cpp#L113), [`ValidateWalHeader`](../../src/recovery/log_manager.cpp#L72), [`WriterLoop`](../../src/recovery/log_manager.cpp#L255), [`WriteWalHeader`](../../src/recovery/log_manager.cpp#L60), [`~LogManager`](../../src/recovery/log_manager.cpp#L56)

**`LogRecord`** ([log_record.cpp](reference/src/recovery/log_record.cpp.md), [log_record.h](reference/src/recovery/log_record.h.md)): [`Abort`](../../src/recovery/log_record.cpp#L128), [`AddPageImage`](../../src/recovery/log_record.cpp#L189), [`Begin`](../../src/recovery/log_record.cpp#L122), [`BTreeSmo`](../../src/recovery/log_record.cpp#L181), [`Clr`](../../src/recovery/log_record.cpp#L218), [`Commit`](../../src/recovery/log_record.cpp#L125), [`Decode`](../../src/recovery/log_record.cpp#L300), [`Delete`](../../src/recovery/log_record.cpp#L153), [`EncodedSize`](../../src/recovery/log_record.cpp#L244), [`EncodeInto`](../../src/recovery/log_record.cpp#L248), [`FormatPage`](../../src/recovery/log_record.cpp#L237), [`IndexDelete`](../../src/recovery/log_record.cpp#L171), [`IndexInsert`](../../src/recovery/log_record.cpp#L161), [`Insert`](../../src/recovery/log_record.cpp#L135), [`LinkPage`](../../src/recovery/log_record.cpp#L228), [`NeedsRedo`](../../src/recovery/log_record.h#L175), [`PageImage`](../../src/recovery/log_record.cpp#L206), [`PageImageCount`](../../src/recovery/log_record.cpp#L197), [`PageImageId`](../../src/recovery/log_record.cpp#L202), [`PeekSize`](../../src/recovery/log_record.cpp#L289), [`RedoPages`](../../src/recovery/log_record.cpp#L210), [`ToString`](../../src/recovery/log_record.cpp#L347), [`TxnEnd`](../../src/recovery/log_record.cpp#L131), [`Update`](../../src/recovery/log_record.cpp#L143)

**`LogStats`** ([log_manager.h](reference/src/recovery/log_manager.h.md)): [`records_per_flush`](../../src/recovery/log_manager.h#L61)

**`LruKReplacer`** ([lru_k_replacer.cpp](reference/src/buffer/replacer/lru_k_replacer.cpp.md), [lru_k_replacer.h](reference/src/buffer/replacer/lru_k_replacer.h.md)): [`ColdPushBack`](../../src/buffer/replacer/lru_k_replacer.cpp#L24), [`ColdUnlink`](../../src/buffer/replacer/lru_k_replacer.cpp#L15), [`Evict`](../../src/buffer/replacer/lru_k_replacer.cpp#L90), [`LruKReplacer`](../../src/buffer/replacer/lru_k_replacer.cpp#L9), [`Name`](../../src/buffer/replacer/lru_k_replacer.h#L43), [`RecordAccess`](../../src/buffer/replacer/lru_k_replacer.cpp#L34), [`Remove`](../../src/buffer/replacer/lru_k_replacer.cpp#L130), [`SetEvictable`](../../src/buffer/replacer/lru_k_replacer.cpp#L76), [`Size`](../../src/buffer/replacer/lru_k_replacer.h#L42)

**`LruKReplacer::Entry`** ([lru_k_replacer.h](reference/src/buffer/replacer/lru_k_replacer.h.md)): [`KthMostRecent`](../../src/buffer/replacer/lru_k_replacer.h#L63)

**`LruReplacer`** ([lru_replacer.cpp](reference/src/buffer/replacer/lru_replacer.cpp.md), [lru_replacer.h](reference/src/buffer/replacer/lru_replacer.h.md)): [`Evict`](../../src/buffer/replacer/lru_replacer.cpp#L52), [`LruReplacer`](../../src/buffer/replacer/lru_replacer.cpp#L7), [`Name`](../../src/buffer/replacer/lru_replacer.h#L28), [`PushFront`](../../src/buffer/replacer/lru_replacer.cpp#L19), [`RecordAccess`](../../src/buffer/replacer/lru_replacer.cpp#L31), [`Remove`](../../src/buffer/replacer/lru_replacer.cpp#L60), [`SetEvictable`](../../src/buffer/replacer/lru_replacer.cpp#L42), [`Size`](../../src/buffer/replacer/lru_replacer.h#L27), [`Unlink`](../../src/buffer/replacer/lru_replacer.cpp#L9)

**`NestedLoopJoinExecutor`** ([executor.cpp](reference/src/execution/executor.cpp.md)): [`Combine`](../../src/execution/executor.cpp#L696), [`EmitUnmatchedRight`](../../src/execution/executor.cpp#L724), [`Init`](../../src/execution/executor.cpp#L637), [`NestedLoopJoinExecutor`](../../src/execution/executor.cpp#L630), [`Next`](../../src/execution/executor.cpp#L649), [`output_names`](../../src/execution/executor.cpp#L693), [`PadRight`](../../src/execution/executor.cpp#L711)

**`NodeView`** ([b_plus_tree_page.h](reference/src/index/b_plus_tree_page.h.md)): [`free_ptr`](../../src/index/b_plus_tree_page.h#L67), [`is_leaf`](../../src/index/b_plus_tree_page.h#L71), [`key_count`](../../src/index/b_plus_tree_page.h#L66), [`level`](../../src/index/b_plus_tree_page.h#L70), [`next_page`](../../src/index/b_plus_tree_page.h#L68), [`NodeView`](../../src/index/b_plus_tree_page.h#L64), [`prev_page`](../../src/index/b_plus_tree_page.h#L69), [`slot_size`](../../src/index/b_plus_tree_page.h#L74), [`SlotAt`](../../src/index/b_plus_tree_page.h#L77)

**`Owner`** ([read_marks.cpp](reference/src/buffer/read_marks.cpp.md)): [`Owner`](../../src/buffer/read_marks.cpp#L27), [`~Owner`](../../src/buffer/read_marks.cpp#L42)

**`PageGuard`** ([buffer_pool_manager.cpp](reference/src/buffer/buffer_pool_manager.cpp.md), [page_guard.h](reference/src/buffer/page_guard.h.md)): [`data`](../../src/buffer/page_guard.h#L55), [`Drop`](../../src/buffer/buffer_pool_manager.cpp#L332), [`frame`](../../src/buffer/page_guard.h#L69), [`MarkDirty`](../../src/buffer/page_guard.h#L64), [`mutable_data`](../../src/buffer/page_guard.h#L59), [`operator=`](../../src/buffer/page_guard.h#L37), [`page_id`](../../src/buffer/page_guard.h#L51), [`PageGuard`](../../src/buffer/page_guard.h#L29), [`valid`](../../src/buffer/page_guard.h#L50), [`~PageGuard`](../../src/buffer/page_guard.h#L30)

**`PageHeader`** ([page_layout.cpp](reference/src/storage/page/page_layout.cpp.md)): [`Decode`](../../src/storage/page/page_layout.cpp#L30), [`Encode`](../../src/storage/page/page_layout.cpp#L43)

**`Parser`** ([parse_expression.cpp](reference/src/parser/parse_expression.cpp.md), [parser.cpp](reference/src/parser/parser.cpp.md), [parser.h](reference/src/parser/parser.h.md)): [`Advance`](../../src/parser/parser.cpp#L64), [`AtSelect`](../../src/parser/parser.h#L68), [`Check`](../../src/parser/parser.h#L118), [`ErrorAt`](../../src/parser/parser.cpp#L77), [`Expect`](../../src/parser/parser.cpp#L70), [`Intern`](../../src/parser/parser.h#L138), [`MakeNode`](../../src/parser/parser.h#L128), [`Match`](../../src/parser/parser.cpp#L58), [`MatchIfExists`](../../src/parser/parser.cpp#L475), [`MatchWord`](../../src/parser/parser.cpp#L118), [`Parse`](../../src/parser/parser.cpp#L24), [`ParseAlter`](../../src/parser/parser.cpp#L698), [`ParseCheck`](../../src/parser/parser.cpp#L509), [`ParseColumnDef`](../../src/parser/parser.cpp#L560), [`ParseColumnNames`](../../src/parser/parser.cpp#L486), [`ParseConstraintName`](../../src/parser/parser.cpp#L503), [`ParseCreate`](../../src/parser/parser.cpp#L610), [`ParseCreateView`](../../src/parser/parser.cpp#L677), [`ParseDelete`](../../src/parser/parser.cpp#L402), [`ParseDrop`](../../src/parser/parser.cpp#L755), [`ParseExplain`](../../src/parser/parser.cpp#L793), [`ParseExpr`](../../src/parser/parse_expression.cpp#L121), [`ParseFrameBound`](../../src/parser/parse_expression.cpp#L160), [`ParseFromClause`](../../src/parser/parser.cpp#L254), [`ParseInfix`](../../src/parser/parse_expression.cpp#L438), [`ParseInsert`](../../src/parser/parser.cpp#L337), [`ParseOrderBy`](../../src/parser/parse_expression.cpp#L143), [`ParsePrefix`](../../src/parser/parse_expression.cpp#L226), [`Parser`](../../src/parser/parser.h#L57), [`ParseReferences`](../../src/parser/parser.cpp#L519), [`ParseSelect`](../../src/parser/parser.cpp#L161), [`ParseSelectCore`](../../src/parser/parser.cpp#L214), [`ParseSetOperation`](../../src/parser/parser.cpp#L128), [`ParseSize`](../../src/parser/parser.cpp#L415), [`ParseStatement`](../../src/parser/parser.cpp#L85), [`ParseTableConstraint`](../../src/parser/parser.cpp#L546), [`ParseTableRef`](../../src/parser/parser.cpp#L303), [`ParseTransaction`](../../src/parser/parser.cpp#L781), [`ParseTypeName`](../../src/parser/parser.cpp#L426), [`ParseUpdate`](../../src/parser/parser.cpp#L377), [`ParseWindow`](../../src/parser/parse_expression.cpp#L184), [`Peek`](../../src/parser/parser.cpp#L53), [`Run`](../../src/parser/parser.cpp#L32), [`TextSince`](../../src/parser/parser.cpp#L497)

**`Parser::Nesting`** ([parser.h](reference/src/parser/parser.h.md)): [`Nesting`](../../src/parser/parser.h#L151), [`operator=`](../../src/parser/parser.h#L154), [`too_deep`](../../src/parser/parser.h#L155), [`~Nesting`](../../src/parser/parser.h#L152)

**`PlanCost`** ([cost_model.cpp](reference/src/planner/cost_model.cpp.md), [cost_model.h](reference/src/planner/cost_model.h.md)): [`IsBetterThan`](../../src/planner/cost_model.h#L43), [`ToString`](../../src/planner/cost_model.cpp#L10)

**`ProjectionExecutor`** ([executor.cpp](reference/src/execution/executor.cpp.md)): [`Init`](../../src/execution/executor.cpp#L469), [`Next`](../../src/execution/executor.cpp#L471), [`output_names`](../../src/execution/executor.cpp#L503), [`ProjectionExecutor`](../../src/execution/executor.cpp#L458), [`set_visible_columns`](../../src/execution/executor.cpp#L507), [`visible_columns`](../../src/execution/executor.cpp#L508)

**`QueryResult`** ([executor.cpp](reference/src/execution/executor.cpp.md)): [`ToString`](../../src/execution/executor.cpp#L2303)

**`Reader`** ([main.cpp](reference/tools/slate-dump/main.cpp.md)): [`file_size`](../../tools/slate-dump/main.cpp#L90), [`Open`](../../tools/slate-dump/main.cpp#L74), [`page_capacity`](../../tools/slate-dump/main.cpp#L89), [`Read`](../../tools/slate-dump/main.cpp#L84)

**`ReadMarks`** ([read_marks.cpp](reference/src/buffer/read_marks.cpp.md)): [`Mine`](../../src/buffer/read_marks.cpp#L50), [`WaitUntilUnread`](../../src/buffer/read_marks.cpp#L58)

**`ReadPageGuard`** ([page_guard.h](reference/src/buffer/page_guard.h.md)): [`data`](../../src/buffer/page_guard.h#L99), [`Drop`](../../src/buffer/page_guard.h#L102), [`frame`](../../src/buffer/page_guard.h#L100), [`operator=`](../../src/buffer/page_guard.h#L87), [`page_id`](../../src/buffer/page_guard.h#L98), [`ReadPageGuard`](../../src/buffer/page_guard.h#L81), [`valid`](../../src/buffer/page_guard.h#L97), [`~ReadPageGuard`](../../src/buffer/page_guard.h#L84)

**`RecoveryManager`** ([recovery_manager.cpp](reference/src/recovery/recovery_manager.cpp.md), [recovery_manager.h](reference/src/recovery/recovery_manager.h.md)): [`Analyze`](../../src/recovery/recovery_manager.cpp#L32), [`Recover`](../../src/recovery/recovery_manager.cpp#L462), [`RecoveryManager`](../../src/recovery/recovery_manager.h#L127), [`Redo`](../../src/recovery/recovery_manager.cpp#L174), [`set_index_redo`](../../src/recovery/recovery_manager.h#L137), [`set_index_undo`](../../src/recovery/recovery_manager.h#L146), [`Undo`](../../src/recovery/recovery_manager.cpp#L342)

**`RedoStats`** ([recovery_manager.cpp](reference/src/recovery/recovery_manager.cpp.md)): [`ToString`](../../src/recovery/recovery_manager.cpp#L136)

**`Replacer`** ([replacer.h](reference/src/buffer/replacer/replacer.h.md)): [`Evict`](../../src/buffer/replacer/replacer.h#L47), [`Name`](../../src/buffer/replacer/replacer.h#L52), [`RecordAccess`](../../src/buffer/replacer/replacer.h#L45), [`Remove`](../../src/buffer/replacer/replacer.h#L48), [`SetEvictable`](../../src/buffer/replacer/replacer.h#L46), [`Size`](../../src/buffer/replacer/replacer.h#L51), [`~Replacer`](../../src/buffer/replacer/replacer.h#L43)

**`Result`** ([status.h](reference/include/slate/status.h.md)): [`ok`](../../include/slate/status.h#L146), [`operator bool`](../../include/slate/status.h#L147), [`operator*`](../../include/slate/status.h#L163), [`operator->`](../../include/slate/status.h#L161), [`operator=`](../../include/slate/status.h#L142), [`Require`](../../include/slate/status.h#L173), [`Result`](../../include/slate/status.h#L132), [`Result<T>`](../../include/slate/status.h#L132), [`status`](../../include/slate/status.h#L149), [`value`](../../include/slate/status.h#L157), [`value_or`](../../include/slate/status.h#L168)

**`RID`** ([tuple.h](reference/src/storage/tuple/tuple.h.md)): [`Decode`](../../src/storage/tuple/tuple.h#L39), [`Encode`](../../src/storage/tuple/tuple.h#L35), [`IsValid`](../../src/storage/tuple/tuple.h#L24), [`operator<`](../../src/storage/tuple/tuple.h#L28), [`operator==`](../../src/storage/tuple/tuple.h#L25), [`ToString`](../../src/storage/tuple/tuple.h#L31)

**`RidHash`** ([tuple.h](reference/src/storage/tuple/tuple.h.md)): [`operator()`](../../src/storage/tuple/tuple.h#L45)

**`Row`** ([executor.h](reference/src/execution/executor.h.md)): [`operator=`](../../src/execution/executor.h#L53), [`Own`](../../src/execution/executor.h#L69), [`Row`](../../src/execution/executor.h#L51)

**`RowLockInterface`** ([lock_interface.h](reference/src/storage/table/lock_interface.h.md)): [`LockRowForRead`](../../src/storage/table/lock_interface.h#L35), [`LockRowForWrite`](../../src/storage/table/lock_interface.h#L36), [`LockTableForRead`](../../src/storage/table/lock_interface.h#L23), [`LockTableForScan`](../../src/storage/table/lock_interface.h#L32), [`LockTableForWrite`](../../src/storage/table/lock_interface.h#L33), [`ReleaseRowAfterRead`](../../src/storage/table/lock_interface.h#L53), [`TryLockRowForWrite`](../../src/storage/table/lock_interface.h#L48), [`~RowLockInterface`](../../src/storage/table/lock_interface.h#L20)

**`RowWriter`** ([executor.cpp](reference/src/execution/executor.cpp.md)): [`CarryOut`](../../src/execution/executor.cpp#L1804), [`Check`](../../src/execution/executor.cpp#L1770), [`Delete`](../../src/execution/executor.cpp#L1715), [`Doubt`](../../src/execution/executor.cpp#L1732), [`Exists`](../../src/execution/executor.cpp#L1866), [`FindReferring`](../../src/execution/executor.cpp#L1834), [`Finish`](../../src/execution/executor.cpp#L1743), [`Follow`](../../src/execution/executor.cpp#L1783), [`Insert`](../../src/execution/executor.cpp#L1656), [`LookUp`](../../src/execution/executor.cpp#L1878), [`References`](../../src/execution/executor.cpp#L1778), [`RowWriter`](../../src/execution/executor.cpp#L1646), [`Update`](../../src/execution/executor.cpp#L1669), [`Violation`](../../src/execution/executor.cpp#L1901)

**`Schema`** ([schema.cpp](reference/src/catalog/schema.cpp.md), [schema.h](reference/src/catalog/schema.h.md)): [`all_fixed`](../../src/catalog/schema.h#L73), [`column`](../../src/catalog/schema.h#L57), [`column_count`](../../src/catalog/schema.h#L56), [`ColumnIndex`](../../src/catalog/schema.cpp#L79), [`columns`](../../src/catalog/schema.h#L58), [`Create`](../../src/catalog/schema.cpp#L25), [`fixed_offset`](../../src/catalog/schema.h#L68), [`fixed_region_size`](../../src/catalog/schema.h#L64), [`ForQuery`](../../src/catalog/schema.h#L50), [`null_bitmap_bytes`](../../src/catalog/schema.h#L63), [`Schema`](../../src/catalog/schema.h#L44), [`ToString`](../../src/catalog/schema.cpp#L86), [`var_column_count`](../../src/catalog/schema.h#L65), [`var_index`](../../src/catalog/schema.h#L70)

**`SeqScanExecutor`** ([executor.cpp](reference/src/execution/executor.cpp.md)): [`current_rid`](../../src/execution/executor.cpp#L64), [`Init`](../../src/execution/executor.cpp#L30), [`Next`](../../src/execution/executor.cpp#L36), [`NextWithRid`](../../src/execution/executor.cpp#L66), [`output_names`](../../src/execution/executor.cpp#L59), [`SeqScanExecutor`](../../src/execution/executor.cpp#L23), [`table`](../../src/execution/executor.cpp#L82), [`TakeBack`](../../src/execution/executor.cpp#L61)

**`SetOpExecutor`** ([executor.cpp](reference/src/execution/executor.cpp.md)): [`Init`](../../src/execution/executor.cpp#L1168), [`KeyOf`](../../src/execution/executor.cpp#L1221), [`Next`](../../src/execution/executor.cpp#L1179), [`NextFrom`](../../src/execution/executor.cpp#L1205), [`output_names`](../../src/execution/executor.cpp#L1200), [`SetOpExecutor`](../../src/execution/executor.cpp#L1164)

**`SlidingAggregate`** ([window_executor.cpp](reference/src/execution/window_executor.cpp.md)): [`Add`](../../src/execution/window_executor.cpp#L56), [`Over`](../../src/execution/window_executor.cpp#L30), [`SlidingAggregate`](../../src/execution/window_executor.cpp#L26)

**`SlottedPage`** ([slotted_page.cpp](reference/src/storage/page/slotted_page.cpp.md), [slotted_page.h](reference/src/storage/page/slotted_page.h.md)): [`Compact`](../../src/storage/page/slotted_page.cpp#L427), [`Delete`](../../src/storage/page/slotted_page.cpp#L314), [`DropDeadTail`](../../src/storage/page/slotted_page.cpp#L359), [`Initialize`](../../src/storage/page/slotted_page.cpp#L155), [`Insert`](../../src/storage/page/slotted_page.cpp#L174), [`MutableSlotAt`](../../src/storage/page/slotted_page.h#L162), [`ReachSlot`](../../src/storage/page/slotted_page.cpp#L335), [`RedoDeleteAt`](../../src/storage/page/slotted_page.cpp#L420), [`RedoForwardAt`](../../src/storage/page/slotted_page.cpp#L410), [`RedoPlaceAt`](../../src/storage/page/slotted_page.cpp#L369), [`set_free_ptr`](../../src/storage/page/slotted_page.h#L161), [`set_next_page`](../../src/storage/page/slotted_page.h#L154), [`set_slot_count`](../../src/storage/page/slotted_page.h#L160), [`SetForward`](../../src/storage/page/slotted_page.cpp#L283), [`SetSlot`](../../src/storage/page/slotted_page.cpp#L166), [`SlottedPage`](../../src/storage/page/slotted_page.h#L113), [`Update`](../../src/storage/page/slotted_page.cpp#L220)

**`SortExecutor`** ([executor.cpp](reference/src/execution/executor.cpp.md)): [`Init`](../../src/execution/executor.cpp#L563), [`Next`](../../src/execution/executor.cpp#L600), [`output_names`](../../src/execution/executor.cpp#L605), [`SortExecutor`](../../src/execution/executor.cpp#L558)

**`Stack`** ([04_catalog_persistence.cpp](reference/examples/04_catalog_persistence.cpp.md)): [`Close`](../../examples/04_catalog_persistence.cpp#L34), [`Open`](../../examples/04_catalog_persistence.cpp#L25)

**`Status`** ([status.h](reference/include/slate/status.h.md), [status.cpp](reference/src/common/status.cpp.md)): [`AlreadyExists`](../../include/slate/status.h#L82), [`code`](../../include/slate/status.h#L93), [`Corruption`](../../include/slate/status.h#L79), [`Internal`](../../include/slate/status.h#L87), [`InvalidArgument`](../../include/slate/status.h#L83), [`IoError`](../../include/slate/status.h#L80), [`Is`](../../include/slate/status.h#L100), [`IsFatal`](../../include/slate/status.h#L99), [`message`](../../include/slate/status.h#L96), [`NotFound`](../../include/slate/status.h#L81), [`NotImplemented`](../../include/slate/status.h#L86), [`Ok`](../../include/slate/status.h#L75), [`ok`](../../include/slate/status.h#L90), [`operator bool`](../../include/slate/status.h#L91), [`operator=`](../../include/slate/status.h#L72), [`operator==`](../../include/slate/status.h#L109), [`OutOfMemory`](../../include/slate/status.h#L88), [`OutOfRange`](../../include/slate/status.h#L85), [`Status`](../../include/slate/status.h#L65), [`ToString`](../../src/common/status.cpp#L53), [`TypeMismatch`](../../include/slate/status.h#L84), [`WithContext`](../../src/common/status.cpp#L63), [`~Status`](../../include/slate/status.h#L73)

**`StructureChange`** ([b_plus_tree.cpp](reference/src/index/b_plus_tree.cpp.md)): [`Add`](../../src/index/b_plus_tree.cpp#L196), [`Allocate`](../../src/index/b_plus_tree.cpp#L151), [`Fetch`](../../src/index/b_plus_tree.cpp#L143), [`Free`](../../src/index/b_plus_tree.cpp#L158), [`Install`](../../src/index/b_plus_tree.cpp#L160), [`operator=`](../../src/index/b_plus_tree.cpp#L132), [`StructureChange`](../../src/index/b_plus_tree.cpp#L130), [`~StructureChange`](../../src/index/b_plus_tree.cpp#L133)

**`SubqueryRunner`** ([executor.cpp](reference/src/execution/executor.cpp.md)): [`Get`](../../src/execution/executor.cpp#L2329), [`Run`](../../src/execution/executor.cpp#L2358), [`SubqueryRunner`](../../src/execution/executor.cpp#L2327)

**`SubquerySource`** ([expression_evaluator.h](reference/src/execution/expression_evaluator.h.md)): [`Get`](../../src/execution/expression_evaluator.h#L49), [`~SubquerySource`](../../src/execution/expression_evaluator.h#L46)

**`TableHeap`** ([table_heap.cpp](reference/src/storage/table/table_heap.cpp.md), [table_heap.h](reference/src/storage/table/table_heap.h.md)): [`Begin`](../../src/storage/table/table_heap.cpp#L348), [`CaptureSlot`](../../src/storage/table/table_heap.cpp#L201), [`CountPages`](../../src/storage/table/table_heap.cpp#L334), [`CountTuples`](../../src/storage/table/table_heap.cpp#L325), [`Create`](../../src/storage/table/table_heap.cpp#L9), [`DeleteTuple`](../../src/storage/table/table_heap.cpp#L308), [`End`](../../src/storage/table/table_heap.h#L142), [`first_page_id`](../../src/storage/table/table_heap.h#L144), [`ForwardSlot`](../../src/storage/table/table_heap.cpp#L229), [`GetTuple`](../../src/storage/table/table_heap.cpp#L166), [`InsertTuple`](../../src/storage/table/table_heap.cpp#L78), [`log`](../../src/storage/table/table_heap.h#L149), [`LogAndStamp`](../../src/storage/table/table_heap.cpp#L47), [`Open`](../../src/storage/table/table_heap.cpp#L34), [`operator=`](../../src/storage/table/table_heap.h#L104), [`OverwriteSlot`](../../src/storage/table/table_heap.cpp#L218), [`pool`](../../src/storage/table/table_heap.h#L145), [`set_log`](../../src/storage/table/table_heap.h#L148), [`TableHeap`](../../src/storage/table/table_heap.h#L98), [`UpdateTuple`](../../src/storage/table/table_heap.cpp#L256), [`VacateSlot`](../../src/storage/table/table_heap.cpp#L245)

**`TableInfo`** ([catalog.h](reference/src/catalog/catalog.h.md)): [`AdjustRowEstimate`](../../src/catalog/catalog.h#L123)

**`TableIterator`** ([table_heap.cpp](reference/src/storage/table/table_heap.cpp.md), [table_heap.h](reference/src/storage/table/table_heap.h.md)): [`AtEnd`](../../src/storage/table/table_heap.h#L54), [`CopyPage`](../../src/storage/table/table_heap.cpp#L390), [`Fail`](../../src/storage/table/table_heap.cpp#L385), [`FindRow`](../../src/storage/table/table_heap.cpp#L430), [`operator!=`](../../src/storage/table/table_heap.h#L62), [`operator++`](../../src/storage/table/table_heap.cpp#L377), [`operator==`](../../src/storage/table/table_heap.h#L61), [`ReadForwarded`](../../src/storage/table/table_heap.cpp#L397), [`rid`](../../src/storage/table/table_heap.h#L55), [`status`](../../src/storage/table/table_heap.h#L58), [`TableIterator`](../../src/storage/table/table_heap.h#L52), [`tuple`](../../src/storage/table/table_heap.h#L57)

**`TableStats`** ([cost_model.h](reference/src/planner/cost_model.h.md)): [`rows_per_page`](../../src/planner/cost_model.h#L32)

**`Transaction`** ([transaction.h](reference/src/concurrency/transaction.h.md)): [`Abort`](../../src/concurrency/transaction.h#L82), [`abort_reason`](../../src/concurrency/transaction.h#L78), [`begin_lsn`](../../src/concurrency/transaction.h#L95), [`context`](../../src/concurrency/transaction.h#L91), [`ForgetRowLock`](../../src/concurrency/transaction.h#L131), [`ForgetTableLock`](../../src/concurrency/transaction.h#L123), [`has_changes`](../../src/concurrency/transaction.h#L98), [`id`](../../src/concurrency/transaction.h#L65), [`IsAborted`](../../src/concurrency/transaction.h#L76), [`isolation`](../../src/concurrency/transaction.h#L66), [`RecordRowLock`](../../src/concurrency/transaction.h#L127), [`RecordTableLock`](../../src/concurrency/transaction.h#L108), [`row_locks`](../../src/concurrency/transaction.h#L141), [`set_begin_lsn`](../../src/concurrency/transaction.h#L96), [`set_state`](../../src/concurrency/transaction.h#L72), [`state`](../../src/concurrency/transaction.h#L68), [`table_lock`](../../src/concurrency/transaction.h#L113), [`table_locks`](../../src/concurrency/transaction.h#L135), [`TakeTableLocks`](../../src/concurrency/transaction.h#L119), [`Transaction`](../../src/concurrency/transaction.h#L62)

**`TransactionManager`** ([transaction_manager.cpp](reference/src/concurrency/transaction_manager.cpp.md), [transaction_manager.h](reference/src/concurrency/transaction_manager.h.md)): [`Abort`](../../src/concurrency/transaction_manager.cpp#L64), [`active_count`](../../src/concurrency/transaction_manager.cpp#L206), [`Begin`](../../src/concurrency/transaction_manager.cpp#L12), [`Commit`](../../src/concurrency/transaction_manager.cpp#L29), [`Get`](../../src/concurrency/transaction_manager.cpp#L199), [`next_txn_id`](../../src/concurrency/transaction_manager.h#L82), [`RollbackChain`](../../src/concurrency/transaction_manager.cpp#L115), [`RollbackTo`](../../src/concurrency/transaction_manager.cpp#L193), [`RunIfIdle`](../../src/concurrency/transaction_manager.cpp#L184), [`set_index_undo`](../../src/concurrency/transaction_manager.h#L70), [`set_next_txn_id`](../../src/concurrency/transaction_manager.h#L85), [`ShardOf`](../../src/concurrency/transaction_manager.h#L110), [`stats`](../../src/concurrency/transaction_manager.cpp#L215), [`TransactionManager`](../../src/concurrency/transaction_manager.h#L43)

**`Tuple`** ([tuple.cpp](reference/src/storage/tuple/tuple.cpp.md), [tuple.h](reference/src/storage/tuple/tuple.h.md)): [`Build`](../../src/storage/tuple/tuple.cpp#L58), [`bytes`](../../src/storage/tuple/tuple.h#L129), [`Copy`](../../src/storage/tuple/tuple.cpp#L158), [`empty`](../../src/storage/tuple/tuple.h#L132), [`GetValue`](../../src/storage/tuple/tuple.h#L135), [`header`](../../src/storage/tuple/tuple.h#L138), [`IsNull`](../../src/storage/tuple/tuple.h#L134), [`mutable_bytes`](../../src/storage/tuple/tuple.h#L130), [`operator TupleRef`](../../src/storage/tuple/tuple.h#L127), [`ref`](../../src/storage/tuple/tuple.h#L126), [`SetHeader`](../../src/storage/tuple/tuple.h#L139), [`size`](../../src/storage/tuple/tuple.h#L131), [`ToString`](../../src/storage/tuple/tuple.h#L141), [`Tuple`](../../src/storage/tuple/tuple.h#L121)

**`TupleHeader`** ([tuple.cpp](reference/src/storage/tuple/tuple.cpp.md)): [`Decode`](../../src/storage/tuple/tuple.cpp#L40), [`Encode`](../../src/storage/tuple/tuple.cpp#L50)

**`TupleRef`** ([tuple.cpp](reference/src/storage/tuple/tuple.cpp.md), [tuple.h](reference/src/storage/tuple/tuple.h.md)): [`bytes`](../../src/storage/tuple/tuple.h#L99), [`empty`](../../src/storage/tuple/tuple.h#L101), [`GetValue`](../../src/storage/tuple/tuple.cpp#L169), [`header`](../../src/storage/tuple/tuple.h#L103), [`IsNull`](../../src/storage/tuple/tuple.cpp#L164), [`size`](../../src/storage/tuple/tuple.h#L100), [`ToString`](../../src/storage/tuple/tuple.cpp#L249), [`TupleRef`](../../src/storage/tuple/tuple.h#L96), [`Validate`](../../src/storage/tuple/tuple.cpp#L221)

**`TxnLockAdapter`** ([txn_lock_adapter.cpp](reference/src/concurrency/txn_lock_adapter.cpp.md), [txn_lock_adapter.h](reference/src/concurrency/txn_lock_adapter.h.md)): [`HoldsSharedLocks`](../../src/concurrency/txn_lock_adapter.h#L42), [`LockRowForRead`](../../src/concurrency/txn_lock_adapter.cpp#L35), [`LockRowForWrite`](../../src/concurrency/txn_lock_adapter.cpp#L40), [`LockTableForRead`](../../src/concurrency/txn_lock_adapter.cpp#L5), [`LockTableForScan`](../../src/concurrency/txn_lock_adapter.cpp#L12), [`LockTableForWrite`](../../src/concurrency/txn_lock_adapter.cpp#L31), [`ReleaseRowAfterRead`](../../src/concurrency/txn_lock_adapter.cpp#L52), [`TakesSharedLocks`](../../src/concurrency/txn_lock_adapter.h#L39), [`TryLockRowForWrite`](../../src/concurrency/txn_lock_adapter.cpp#L44), [`TxnLockAdapter`](../../src/concurrency/txn_lock_adapter.h#L27)

**`UndoStats`** ([recovery_manager.cpp](reference/src/recovery/recovery_manager.cpp.md)): [`ToString`](../../src/recovery/recovery_manager.cpp#L336)

**`Value`** ([value.h](reference/include/slate/value.h.md), [value.cpp](reference/src/common/value.cpp.md)): [`AsBigInt`](../../include/slate/value.h#L137), [`AsBoolean`](../../include/slate/value.h#L135), [`AsDecimal`](../../include/slate/value.h#L141), [`AsDouble`](../../include/slate/value.h#L139), [`AsFloat`](../../include/slate/value.h#L138), [`AsInteger`](../../include/slate/value.h#L136), [`AsString`](../../include/slate/value.h#L140), [`BigInt`](../../include/slate/value.h#L85), [`Blob`](../../include/slate/value.h#L108), [`Boolean`](../../include/slate/value.h#L83), [`Compare`](../../src/common/value.cpp#L102), [`Date`](../../include/slate/value.h#L88), [`Decimal`](../../include/slate/value.h#L93), [`Double`](../../include/slate/value.h#L87), [`Float`](../../include/slate/value.h#L86), [`GetBigInt`](../../src/common/value.cpp#L66), [`GetDouble`](../../src/common/value.cpp#L79), [`GetString`](../../src/common/value.cpp#L96), [`Identical`](../../src/common/value.cpp#L164), [`Integer`](../../include/slate/value.h#L84), [`IsNull`](../../include/slate/value.h#L131), [`MakeStr`](../../include/slate/value.h#L162), [`Null`](../../include/slate/value.h#L77), [`ParseDecimal`](../../src/common/value.cpp#L64), [`scale`](../../include/slate/value.h#L144), [`Text`](../../include/slate/value.h#L107), [`Timestamp`](../../include/slate/value.h#L89), [`ToString`](../../src/common/value.cpp#L182), [`type`](../../include/slate/value.h#L130), [`Value`](../../include/slate/value.h#L75), [`Varchar`](../../include/slate/value.h#L106)

**`WindowExecutor`** ([window_executor.cpp](reference/src/execution/window_executor.cpp.md)): [`Arrange`](../../src/execution/window_executor.cpp#L137), [`Compute`](../../src/execution/window_executor.cpp#L206), [`ComputePartition`](../../src/execution/window_executor.cpp#L215), [`Evaluate`](../../src/execution/window_executor.cpp#L125), [`FrameOf`](../../src/execution/window_executor.cpp#L183), [`Init`](../../src/execution/window_executor.cpp#L85), [`Next`](../../src/execution/window_executor.cpp#L105), [`output_names`](../../src/execution/window_executor.cpp#L113), [`WindowExecutor`](../../src/execution/window_executor.cpp#L76)

**`WritePageGuard`** ([page_guard.h](reference/src/buffer/page_guard.h.md)): [`data`](../../src/buffer/page_guard.h#L138), [`Drop`](../../src/buffer/page_guard.h#L142), [`MarkDirty`](../../src/buffer/page_guard.h#L140), [`mutable_data`](../../src/buffer/page_guard.h#L139), [`operator=`](../../src/buffer/page_guard.h#L126), [`page_id`](../../src/buffer/page_guard.h#L137), [`valid`](../../src/buffer/page_guard.h#L136), [`WritePageGuard`](../../src/buffer/page_guard.h#L118), [`~WritePageGuard`](../../src/buffer/page_guard.h#L123)

**`Zipf`** ([replacer_bench.cpp](reference/benchmarks/micro/replacer_bench.cpp.md)): [`operator()`](../../benchmarks/micro/replacer_bench.cpp#L46), [`Zipf`](../../benchmarks/micro/replacer_bench.cpp#L36)


## 18.5 Free functions

| Function | Defined | Described |
|---|---|---|
| `AbortReasonName` | [transaction.cpp:25](../../src/concurrency/transaction.cpp#L25) | [page](reference/src/concurrency/transaction.cpp.md) |
| `Add` | [decimal.cpp:56](../../src/common/decimal.cpp#L56) | [page](reference/src/common/decimal.cpp.md) |
| `AddSigned` | [decimal.cpp:118](../../src/common/decimal.cpp#L118) | [page](reference/src/common/decimal.cpp.md) |
| `AggregateKindName` | [binder.cpp:436](../../src/planner/binder.cpp#L436) | [page](reference/src/planner/binder.cpp.md) |
| `AlterTable` | [executor.cpp:1945](../../src/execution/executor.cpp#L1945) | [page](reference/src/execution/executor.cpp.md) |
| `AppendBigEndian` | [key_codec.cpp:14](../../src/index/key_codec.cpp#L14) | [page](reference/src/index/key_codec.cpp.md) |
| `AppendBytes` | [key_codec.cpp:57](../../src/index/key_codec.cpp#L57) | [page](reference/src/index/key_codec.cpp.md) |
| `AppendDouble` | [key_codec.cpp:32](../../src/index/key_codec.cpp#L32) | [page](reference/src/index/key_codec.cpp.md) |
| `AppendFloat` | [key_codec.cpp:46](../../src/index/key_codec.cpp#L46) | [page](reference/src/index/key_codec.cpp.md) |
| `AppendHashKey` | [value_cast.cpp:386](../../src/common/value_cast.cpp#L386) | [page](reference/src/common/value_cast.cpp.md) |
| `AppendRid` | [key_codec.cpp:284](../../src/index/key_codec.cpp#L284) | [page](reference/src/index/key_codec.cpp.md) |
| `AppendSigned` | [key_codec.cpp:23](../../src/index/key_codec.cpp#L23) | [page](reference/src/index/key_codec.cpp.md) |
| `ApplyToIndexes` | [executor.cpp:1417](../../src/execution/executor.cpp#L1417) | [page](reference/src/execution/executor.cpp.md) |
| `AreLockModesCompatible` | [transaction.cpp:53](../../src/concurrency/transaction.cpp#L53) | [page](reference/src/concurrency/transaction.cpp.md) |
| `AsDouble` | [expression_evaluator.cpp:32](../../src/execution/expression_evaluator.cpp#L32) | [page](reference/src/execution/expression_evaluator.cpp.md) |
| `Basic` | [log_record.cpp:113](../../src/recovery/log_record.cpp#L113) | [page](reference/src/recovery/log_record.cpp.md) |
| `BinaryOpFor` | [parse_expression.cpp:60](../../src/parser/parse_expression.cpp#L60) | [page](reference/src/parser/parse_expression.cpp.md) |
| `BinaryOpName` | [parse_expression.cpp:96](../../src/parser/parse_expression.cpp#L96) | [page](reference/src/parser/parse_expression.cpp.md) |
| `BindError` | [binder_constraints.cpp:17](../../src/planner/binder_constraints.cpp#L17) | [page](reference/src/planner/binder_constraints.cpp.md) |
| `BindError` | [binder_window.cpp:33](../../src/planner/binder_window.cpp#L33) | [page](reference/src/planner/binder_window.cpp.md) |
| `BuildIndex` | [executor.cpp:1488](../../src/execution/executor.cpp#L1488) | [page](reference/src/execution/executor.cpp.md) |
| `BuildOrDie` | [catalog.cpp:45](../../src/catalog/catalog.cpp#L45) | [page](reference/src/catalog/catalog.cpp.md) |
| `BuildRead` | [executor.cpp:1246](../../src/execution/executor.cpp#L1246) | [page](reference/src/execution/executor.cpp.md) |
| `Cast` | [scalar_function.cpp:37](../../src/execution/scalar_function.cpp#L37) | [page](reference/src/execution/scalar_function.cpp.md) |
| `CastValue` | [value_cast.cpp:318](../../src/common/value_cast.cpp#L318) | [page](reference/src/common/value_cast.cpp.md) |
| `CheckExistingRows` | [executor.cpp:1926](../../src/execution/executor.cpp#L1926) | [page](reference/src/execution/executor.cpp.md) |
| `ChooseLeafSplit` | [b_plus_tree.cpp:22](../../src/index/b_plus_tree.cpp#L22) | [page](reference/src/index/b_plus_tree.cpp.md) |
| `CmdFreeList` | [main.cpp:222](../../tools/slate-dump/main.cpp#L222) | [page](reference/tools/slate-dump/main.cpp.md) |
| `CmdPage` | [main.cpp:178](../../tools/slate-dump/main.cpp#L178) | [page](reference/tools/slate-dump/main.cpp.md) |
| `CmdPages` | [main.cpp:206](../../tools/slate-dump/main.cpp#L206) | [page](reference/tools/slate-dump/main.cpp.md) |
| `CmdSummary` | [main.cpp:151](../../tools/slate-dump/main.cpp#L151) | [page](reference/tools/slate-dump/main.cpp.md) |
| `CmdVerify` | [main.cpp:249](../../tools/slate-dump/main.cpp#L249) | [page](reference/tools/slate-dump/main.cpp.md) |
| `CoerceRow` | [executor.cpp:1392](../../src/execution/executor.cpp#L1392) | [page](reference/src/execution/executor.cpp.md) |
| `CollectTargets` | [executor.cpp:2066](../../src/execution/executor.cpp#L2066) | [page](reference/src/execution/executor.cpp.md) |
| `Compare` | [decimal.cpp:52](../../src/common/decimal.cpp#L52) | [page](reference/src/common/decimal.cpp.md) |
| `CompareForSort` | [aggregate_state.h:17](../../src/execution/aggregate_state.h#L17) | [page](reference/src/execution/aggregate_state.h.md) |
| `CompareIntegerToDouble` | [value.cpp:27](../../src/common/value.cpp#L27) | [page](reference/src/common/value.cpp.md) |
| `CompareKeys` | [key_codec.cpp:292](../../src/index/key_codec.cpp#L292) | [page](reference/src/index/key_codec.cpp.md) |
| `ComputePageChecksum` | [page_layout.cpp:54](../../src/storage/page/page_layout.cpp#L54) | [page](reference/src/storage/page/page_layout.cpp.md) |
| `Consume` | [btree_bench.cpp:69](../../benchmarks/micro/btree_bench.cpp#L69) | [page](reference/benchmarks/micro/btree_bench.cpp.md) |
| `ConvertBound` | [value_cast.cpp:95](../../src/common/value_cast.cpp#L95) | [page](reference/src/common/value_cast.cpp.md) |
| `CopyTable` | [executor.cpp:1970](../../src/execution/executor.cpp#L1970) | [page](reference/src/execution/executor.cpp.md) |
| `CountDigits` | [decimal.cpp:84](../../src/common/decimal.cpp#L84) | [page](reference/src/common/decimal.cpp.md) |
| `Crc32c` | [crc32c.h:31](../../src/common/crc32c.h#L31) | [page](reference/src/common/crc32c.h.md) |
| `Crc32cActiveImpl` | [crc32c.cpp:133](../../src/common/crc32c.cpp#L133) | [page](reference/src/common/crc32c.cpp.md) |
| `Crc32cArm` | [crc32c.cpp:68](../../src/common/crc32c.cpp#L68) | [page](reference/src/common/crc32c.cpp.md) |
| `Crc32cImplName` | [crc32c.cpp:135](../../src/common/crc32c.cpp#L135) | [page](reference/src/common/crc32c.cpp.md) |
| `Crc32cScalar` | [crc32c.cpp:97](../../src/common/crc32c.cpp#L97) | [page](reference/src/common/crc32c.cpp.md) |
| `Current` | [stack_guard.cpp:34](../../src/common/stack_guard.cpp#L34) | [page](reference/src/common/stack_guard.cpp.md) |
| `DateArithmetic` | [expression_evaluator.cpp:86](../../src/execution/expression_evaluator.cpp#L86) | [page](reference/src/execution/expression_evaluator.cpp.md) |
| `DatePart` | [scalar_function.cpp:96](../../src/execution/scalar_function.cpp#L96) | [page](reference/src/execution/scalar_function.cpp.md) |
| `DdlTxn` | [executor.cpp:1481](../../src/execution/executor.cpp#L1481) | [page](reference/src/execution/executor.cpp.md) |
| `DecimalAdd` | [decimal.cpp:237](../../src/common/decimal.cpp#L237) | [page](reference/src/common/decimal.cpp.md) |
| `DecimalArithmetic` | [expression_evaluator.cpp:43](../../src/execution/expression_evaluator.cpp#L43) | [page](reference/src/execution/expression_evaluator.cpp.md) |
| `DecimalCompare` | [decimal.cpp:314](../../src/common/decimal.cpp#L314) | [page](reference/src/common/decimal.cpp.md) |
| `DecimalCompareDouble` | [decimal.cpp:374](../../src/common/decimal.cpp#L374) | [page](reference/src/common/decimal.cpp.md) |
| `DecimalDivide` | [decimal.cpp:252](../../src/common/decimal.cpp#L252) | [page](reference/src/common/decimal.cpp.md) |
| `DecimalFit` | [decimal.cpp:343](../../src/common/decimal.cpp#L343) | [page](reference/src/common/decimal.cpp.md) |
| `DecimalFromDouble` | [decimal.cpp:356](../../src/common/decimal.cpp#L356) | [page](reference/src/common/decimal.cpp.md) |
| `DecimalFromInteger` | [decimal.cpp:354](../../src/common/decimal.cpp#L354) | [page](reference/src/common/decimal.cpp.md) |
| `DecimalHashText` | [decimal.cpp:428](../../src/common/decimal.cpp#L428) | [page](reference/src/common/decimal.cpp.md) |
| `DecimalLength` | [decimal.h:25](../../src/common/decimal.h#L25) | [page](reference/src/common/decimal.h.md) |
| `DecimalModulo` | [decimal.cpp:299](../../src/common/decimal.cpp#L299) | [page](reference/src/common/decimal.cpp.md) |
| `DecimalMultiply` | [decimal.cpp:247](../../src/common/decimal.cpp#L247) | [page](reference/src/common/decimal.cpp.md) |
| `DecimalNegate` | [decimal.cpp:310](../../src/common/decimal.cpp#L310) | [page](reference/src/common/decimal.cpp.md) |
| `DecimalParse` | [decimal.cpp:399](../../src/common/decimal.cpp#L399) | [page](reference/src/common/decimal.cpp.md) |
| `DecimalParseExact` | [decimal.cpp:408](../../src/common/decimal.cpp#L408) | [page](reference/src/common/decimal.cpp.md) |
| `DecimalPrecision` | [decimal.h:29](../../src/common/decimal.h#L29) | [page](reference/src/common/decimal.h.md) |
| `DecimalRescale` | [decimal.cpp:324](../../src/common/decimal.cpp#L324) | [page](reference/src/common/decimal.cpp.md) |
| `DecimalScale` | [decimal.h:28](../../src/common/decimal.h#L28) | [page](reference/src/common/decimal.h.md) |
| `DecimalSubtract` | [decimal.cpp:245](../../src/common/decimal.cpp#L245) | [page](reference/src/common/decimal.cpp.md) |
| `DecimalToDouble` | [decimal.cpp:362](../../src/common/decimal.cpp#L362) | [page](reference/src/common/decimal.cpp.md) |
| `DecimalToString` | [decimal.cpp:417](../../src/common/decimal.cpp#L417) | [page](reference/src/common/decimal.cpp.md) |
| `DecodeKey` | [key_codec.cpp:169](../../src/index/key_codec.cpp#L169) | [page](reference/src/index/key_codec.cpp.md) |
| `DefaultText` | [executor.cpp:1546](../../src/execution/executor.cpp#L1546) | [page](reference/src/execution/executor.cpp.md) |
| `DetectImpl` | [crc32c.cpp:83](../../src/common/crc32c.cpp#L83) | [page](reference/src/common/crc32c.cpp.md) |
| `Digits` | [decimal.cpp:129](../../src/common/decimal.cpp#L129) | [page](reference/src/common/decimal.cpp.md) |
| `Divide` | [decimal.cpp:65](../../src/common/decimal.cpp#L65) | [page](reference/src/common/decimal.cpp.md) |
| `DoubleHashText` | [decimal.cpp:432](../../src/common/decimal.cpp#L432) | [page](reference/src/common/decimal.cpp.md) |
| `DropTable` | [executor.cpp:1557](../../src/execution/executor.cpp#L1557) | [page](reference/src/execution/executor.cpp.md) |
| `EncodeIndexEntry` | [executor.cpp:100](../../src/execution/executor.cpp#L100) | [page](reference/src/execution/executor.cpp.md) |
| `EncodeKey` | [key_codec.cpp:79](../../src/index/key_codec.cpp#L79) | [page](reference/src/index/key_codec.cpp.md) |
| `EncodeKeyFromTuple` | [key_codec.cpp:147](../../src/index/key_codec.cpp#L147) | [page](reference/src/index/key_codec.cpp.md) |
| `EqualityIndexKey` | [value_cast.cpp:419](../../src/common/value_cast.cpp#L419) | [page](reference/src/common/value_cast.cpp.md) |
| `ErrnoStatus` | [file_handle_posix.cpp:45](../../src/storage/disk/file_handle_posix.cpp#L45) | [page](reference/src/storage/disk/file_handle_posix.cpp.md) |
| `EvaluateFunction` | [scalar_function.cpp:127](../../src/execution/scalar_function.cpp#L127) | [page](reference/src/execution/scalar_function.cpp.md) |
| `EvaluateInsertRow` | [executor.cpp:1371](../../src/execution/executor.cpp#L1371) | [page](reference/src/execution/executor.cpp.md) |
| `Execute` | [executor.cpp:2407](../../src/execution/executor.cpp#L2407) | [page](reference/src/execution/executor.cpp.md) |
| `ExecuteStatement` | [executor.cpp:2451](../../src/execution/executor.cpp#L2451) | [page](reference/src/execution/executor.cpp.md) |
| `Fail` | [main.cpp:30](../../tools/slate-dump/main.cpp#L30) | [page](reference/tools/slate-dump/main.cpp.md) |
| `FailUnwrap` | [status.cpp:71](../../src/common/status.cpp#L71) | [page](reference/src/common/status.cpp.md) |
| `FeasibleSplit` | [b_plus_tree.cpp:35](../../src/index/b_plus_tree.cpp#L35) | [page](reference/src/index/b_plus_tree.cpp.md) |
| `Find` | [stack_guard.cpp:15](../../src/common/stack_guard.cpp#L15) | [page](reference/src/common/stack_guard.cpp.md) |
| `FirstSlot` | [lock_manager.cpp:18](../../src/concurrency/lock_manager.cpp#L18) | [page](reference/src/concurrency/lock_manager.cpp.md) |
| `Fit` | [decimal.cpp:99](../../src/common/decimal.cpp#L99) | [page](reference/src/common/decimal.cpp.md) |
| `FixedRegionOffset` | [tuple.cpp:20](../../src/storage/tuple/tuple.cpp#L20) | [page](reference/src/storage/tuple/tuple.cpp.md) |
| `FixedTypeSize` | [value.h:47](../../include/slate/value.h#L47) | [page](reference/include/slate/value.h.md) |
| `FormatDate` | [value_cast.cpp:228](../../src/common/value_cast.cpp#L228) | [page](reference/src/common/value_cast.cpp.md) |
| `FormatFloating` | [value.cpp:19](../../src/common/value.cpp#L19) | [page](reference/src/common/value.cpp.md) |
| `FormatTimestamp` | [value_cast.cpp:236](../../src/common/value_cast.cpp#L236) | [page](reference/src/common/value_cast.cpp.md) |
| `FromBool` | [expression_evaluator.cpp:18](../../src/execution/expression_evaluator.cpp#L18) | [page](reference/src/execution/expression_evaluator.cpp.md) |
| `FromInt64` | [value_cast.cpp:25](../../src/common/value_cast.cpp#L25) | [page](reference/src/common/value_cast.cpp.md) |
| `FromTrilean` | [expression_evaluator.cpp:26](../../src/execution/expression_evaluator.cpp#L26) | [page](reference/src/execution/expression_evaluator.cpp.md) |
| `FromWritten` | [decimal.cpp:179](../../src/common/decimal.cpp#L179) | [page](reference/src/common/decimal.cpp.md) |
| `HasFlag` | [file_handle.h:30](../../src/storage/disk/file_handle.h#L30) | [page](reference/src/storage/disk/file_handle.h.md) |
| `HashText` | [decimal.cpp:219](../../src/common/decimal.cpp#L219) | [page](reference/src/common/decimal.cpp.md) |
| `HexDump` | [main.cpp:131](../../tools/slate-dump/main.cpp#L131) | [page](reference/tools/slate-dump/main.cpp.md) |
| `IEquals` | [schema.cpp:12](../../src/catalog/schema.cpp#L12) | [page](reference/src/catalog/schema.cpp.md) |
| `IEquals` | [parse_expression.cpp:81](../../src/parser/parse_expression.cpp#L81) | [page](reference/src/parser/parse_expression.cpp.md) |
| `IEquals` | [binder.cpp:16](../../src/planner/binder.cpp#L16) | [page](reference/src/planner/binder.cpp.md) |
| `IndexKeySchema` | [executor.cpp:112](../../src/execution/executor.cpp#L112) | [page](reference/src/execution/executor.cpp.md) |
| `InfixBindingPower` | [parse_expression.cpp:35](../../src/parser/parse_expression.cpp#L35) | [page](reference/src/parser/parse_expression.cpp.md) |
| `InitCommon` | [b_plus_tree_page.cpp:19](../../src/index/b_plus_tree_page.cpp#L19) | [page](reference/src/index/b_plus_tree_page.cpp.md) |
| `InitializePage` | [page_layout.cpp:93](../../src/storage/page/page_layout.cpp#L93) | [page](reference/src/storage/page/page_layout.cpp.md) |
| `InsertRow` | [executor.cpp:1469](../../src/execution/executor.cpp#L1469) | [page](reference/src/execution/executor.cpp.md) |
| `IntegerArithmetic` | [expression_evaluator.cpp:58](../../src/execution/expression_evaluator.cpp#L58) | [page](reference/src/execution/expression_evaluator.cpp.md) |
| `InternalEntrySize` | [b_plus_tree.cpp:57](../../src/index/b_plus_tree.cpp#L57) | [page](reference/src/index/b_plus_tree.cpp.md) |
| `IsAggregate` | [binder_window.cpp:43](../../src/planner/binder_window.cpp#L43) | [page](reference/src/planner/binder_window.cpp.md) |
| `IsAggregateName` | [binder.cpp:27](../../src/planner/binder.cpp#L27) | [page](reference/src/planner/binder.cpp.md) |
| `IsAssignable` | [value_cast.cpp:308](../../src/common/value_cast.cpp#L308) | [page](reference/src/common/value_cast.cpp.md) |
| `IsBlank` | [main.cpp:103](../../tools/slate-cli/main.cpp#L103) | [page](reference/tools/slate-cli/main.cpp.md) |
| `IsCastable` | [binder.cpp:33](../../src/planner/binder.cpp#L33) | [page](reference/src/planner/binder.cpp.md) |
| `IsFatalCode` | [status.h:58](../../include/slate/status.h#L58) | [page](reference/include/slate/status.h.md) |
| `IsFloating` | [value.h:61](../../include/slate/value.h#L61) | [page](reference/include/slate/value.h.md) |
| `IsIdentifierChar` | [lexer.cpp:75](../../src/parser/lexer.cpp#L75) | [page](reference/src/parser/lexer.cpp.md) |
| `IsIdentifierStart` | [lexer.cpp:72](../../src/parser/lexer.cpp#L72) | [page](reference/src/parser/lexer.cpp.md) |
| `IsIntegral` | [value.h:69](../../include/slate/value.h#L69) | [page](reference/include/slate/value.h.md) |
| `IsKeyword` | [token.h:46](../../src/parser/token.h#L46) | [page](reference/src/parser/token.h.md) |
| `IsLockUpgrade` | [transaction.cpp:70](../../src/concurrency/transaction.cpp#L70) | [page](reference/src/concurrency/transaction.cpp.md) |
| `IsNumeric` | [value.h:64](../../include/slate/value.h#L64) | [page](reference/include/slate/value.h.md) |
| `IsolationLevelName` | [transaction.cpp:5](../../src/concurrency/transaction.cpp#L5) | [page](reference/src/concurrency/transaction.cpp.md) |
| `IsRedoable` | [log_record.cpp:81](../../src/recovery/log_record.cpp#L81) | [page](reference/src/recovery/log_record.cpp.md) |
| `IsStrong` | [lock_manager.cpp:12](../../src/concurrency/lock_manager.cpp#L12) | [page](reference/src/concurrency/lock_manager.cpp.md) |
| `IsSystemTable` | [catalog.cpp:134](../../src/catalog/catalog.cpp#L134) | [page](reference/src/catalog/catalog.cpp.md) |
| `IsTypedLiteral` | [parse_expression.cpp:89](../../src/parser/parse_expression.cpp#L89) | [page](reference/src/parser/parse_expression.cpp.md) |
| `IsUndoable` | [log_record.cpp:97](../../src/recovery/log_record.cpp#L97) | [page](reference/src/recovery/log_record.cpp.md) |
| `IsValidLogRecordType` | [log_record.cpp:58](../../src/recovery/log_record.cpp#L58) | [page](reference/src/recovery/log_record.cpp.md) |
| `IsValidPageType` | [page_layout.cpp:26](../../src/storage/page/page_layout.cpp#L26) | [page](reference/src/storage/page/page_layout.cpp.md) |
| `IsVariableLength` | [value.h:60](../../include/slate/value.h#L60) | [page](reference/include/slate/value.h.md) |
| `JoinOrdinals` | [catalog.cpp:21](../../src/catalog/catalog.cpp#L21) | [page](reference/src/catalog/catalog.cpp.md) |
| `JoinTypeName` | [parser.cpp:13](../../src/parser/parser.cpp#L13) | [page](reference/src/parser/parser.cpp.md) |
| `KeywordsAreSorted` | [lexer.cpp:62](../../src/parser/lexer.cpp#L62) | [page](reference/src/parser/lexer.cpp.md) |
| `LeafEntrySize` | [b_plus_tree.cpp:56](../../src/index/b_plus_tree.cpp#L56) | [page](reference/src/index/b_plus_tree.cpp.md) |
| `LoadU16` | [page_layout.h:27](../../src/storage/page/page_layout.h#L27) | [page](reference/src/storage/page/page_layout.h.md) |
| `LoadU32` | [page_layout.h:32](../../src/storage/page/page_layout.h#L32) | [page](reference/src/storage/page/page_layout.h.md) |
| `LoadU64` | [page_layout.h:37](../../src/storage/page/page_layout.h#L37) | [page](reference/src/storage/page/page_layout.h.md) |
| `LockForWrite` | [table_heap.cpp:65](../../src/storage/table/table_heap.cpp#L65) | [page](reference/src/storage/table/table_heap.cpp.md) |
| `LockModeName` | [transaction.cpp:36](../../src/concurrency/transaction.cpp#L36) | [page](reference/src/concurrency/transaction.cpp.md) |
| `LockTableForWriteOnly` | [table_heap.cpp:71](../../src/storage/table/table_heap.cpp#L71) | [page](reference/src/storage/table/table_heap.cpp.md) |
| `LogRecordTypeName` | [log_record.cpp:37](../../src/recovery/log_record.cpp#L37) | [page](reference/src/recovery/log_record.cpp.md) |
| `LookupKeyword` | [lexer.cpp:113](../../src/parser/lexer.cpp#L113) | [page](reference/src/parser/lexer.cpp.md) |
| `Lookups` | [btree_bench.cpp:73](../../benchmarks/micro/btree_bench.cpp#L73) | [page](reference/benchmarks/micro/btree_bench.cpp.md) |
| `Lower` | [catalog.cpp:13](../../src/catalog/catalog.cpp#L13) | [page](reference/src/catalog/catalog.cpp.md) |
| `Lower` | [lexer.cpp:70](../../src/parser/lexer.cpp#L70) | [page](reference/src/parser/lexer.cpp.md) |
| `Lower` | [binder_constraints.cpp:21](../../src/planner/binder_constraints.cpp#L21) | [page](reference/src/planner/binder_constraints.cpp.md) |
| `Lower` | [binder_window.cpp:37](../../src/planner/binder_window.cpp#L37) | [page](reference/src/planner/binder_window.cpp.md) |
| `LowerIndexBound` | [value_cast.cpp:410](../../src/common/value_cast.cpp#L410) | [page](reference/src/common/value_cast.cpp.md) |
| `Magnitude` | [decimal.cpp:27](../../src/common/decimal.cpp#L27) | [page](reference/src/common/decimal.cpp.md) |
| `Main` | [btree_bench.cpp:151](../../benchmarks/micro/btree_bench.cpp#L151) | [page](reference/benchmarks/micro/btree_bench.cpp.md) |
| `main` | [btree_bench.cpp:162](../../benchmarks/micro/btree_bench.cpp#L162) | [page](reference/benchmarks/micro/btree_bench.cpp.md) |
| `Main` | [btree_concurrency_bench.cpp:166](../../benchmarks/micro/btree_concurrency_bench.cpp#L166) | [page](reference/benchmarks/micro/btree_concurrency_bench.cpp.md) |
| `main` | [btree_concurrency_bench.cpp:205](../../benchmarks/micro/btree_concurrency_bench.cpp#L205) | [page](reference/benchmarks/micro/btree_concurrency_bench.cpp.md) |
| `Main` | [replacer_bench.cpp:182](../../benchmarks/micro/replacer_bench.cpp#L182) | [page](reference/benchmarks/micro/replacer_bench.cpp.md) |
| `main` | [replacer_bench.cpp:205](../../benchmarks/micro/replacer_bench.cpp#L205) | [page](reference/benchmarks/micro/replacer_bench.cpp.md) |
| `Main` | [table_heap_bench.cpp:126](../../benchmarks/micro/table_heap_bench.cpp#L126) | [page](reference/benchmarks/micro/table_heap_bench.cpp.md) |
| `main` | [table_heap_bench.cpp:141](../../benchmarks/micro/table_heap_bench.cpp#L141) | [page](reference/benchmarks/micro/table_heap_bench.cpp.md) |
| `main` | [04_catalog_persistence.cpp:105](../../examples/04_catalog_persistence.cpp#L105) | [page](reference/examples/04_catalog_persistence.cpp.md) |
| `Main` | [main.cpp:179](../../tools/slate-cli/main.cpp#L179) | [page](reference/tools/slate-cli/main.cpp.md) |
| `main` | [main.cpp:251](../../tools/slate-cli/main.cpp#L251) | [page](reference/tools/slate-cli/main.cpp.md) |
| `Main` | [main.cpp:264](../../tools/slate-dump/main.cpp#L264) | [page](reference/tools/slate-dump/main.cpp.md) |
| `main` | [main.cpp:288](../../tools/slate-dump/main.cpp#L288) | [page](reference/tools/slate-dump/main.cpp.md) |
| `Make` | [decimal.cpp:30](../../src/common/decimal.cpp#L30) | [page](reference/src/common/decimal.cpp.md) |
| `MakeIntegral` | [value_cast.cpp:77](../../src/common/value_cast.cpp#L77) | [page](reference/src/common/value_cast.cpp.md) |
| `MakePowers` | [decimal.cpp:17](../../src/common/decimal.cpp#L17) | [page](reference/src/common/decimal.cpp.md) |
| `MakeReplacer` | [replacer.cpp:18](../../src/buffer/replacer/replacer.cpp#L18) | [page](reference/src/buffer/replacer/replacer.cpp.md) |
| `MakeScanMix` | [replacer_bench.cpp:79](../../benchmarks/micro/replacer_bench.cpp#L79) | [page](reference/benchmarks/micro/replacer_bench.cpp.md) |
| `MakeTables` | [crc32c.cpp:27](../../src/common/crc32c.cpp#L27) | [page](reference/src/common/crc32c.cpp.md) |
| `MakeUniform` | [replacer_bench.cpp:58](../../benchmarks/micro/replacer_bench.cpp#L58) | [page](reference/benchmarks/micro/replacer_bench.cpp.md) |
| `MakeWindowExecutor` | [window_executor.cpp:335](../../src/execution/window_executor.cpp#L335) | [page](reference/src/execution/window_executor.cpp.md) |
| `MakeZipfian` | [replacer_bench.cpp:68](../../benchmarks/micro/replacer_bench.cpp#L68) | [page](reference/benchmarks/micro/replacer_bench.cpp.md) |
| `MapCase` | [scalar_function.cpp:28](../../src/execution/scalar_function.cpp#L28) | [page](reference/src/execution/scalar_function.cpp.md) |
| `MeetsChecks` | [executor.cpp:1572](../../src/execution/executor.cpp#L1572) | [page](reference/src/execution/executor.cpp.md) |
| `Mentions` | [binder_constraints.cpp:63](../../src/planner/binder_constraints.cpp#L63) | [page](reference/src/planner/binder_constraints.cpp.md) |
| `MixPageId` | [buffer_pool_manager.cpp:19](../../src/buffer/buffer_pool_manager.cpp#L19) | [page](reference/src/buffer/buffer_pool_manager.cpp.md) |
| `Multiply` | [decimal.cpp:41](../../src/common/decimal.cpp#L41) | [page](reference/src/common/decimal.cpp.md) |
| `NowUnixNanos` | [disk_manager.cpp:17](../../src/storage/disk/disk_manager.cpp#L17) | [page](reference/src/storage/disk/disk_manager.cpp.md) |
| `Ns` | [btree_bench.cpp:17](../../benchmarks/micro/btree_bench.cpp#L17) | [page](reference/benchmarks/micro/btree_bench.cpp.md) |
| `NullBitmapOffset` | [tuple.cpp:18](../../src/storage/tuple/tuple.cpp#L18) | [page](reference/src/storage/tuple/tuple.cpp.md) |
| `operator|` | [file_handle.h:27](../../src/storage/disk/file_handle.h#L27) | [page](reference/src/storage/disk/file_handle.h.md) |
| `OutOfRangeFor` | [value_cast.cpp:21](../../src/common/value_cast.cpp#L21) | [page](reference/src/common/value_cast.cpp.md) |
| `Overlap` | [binder_constraints.cpp:71](../../src/planner/binder_constraints.cpp#L71) | [page](reference/src/planner/binder_constraints.cpp.md) |
| `OwnString` | [scalar_function.cpp:19](../../src/execution/scalar_function.cpp#L19) | [page](reference/src/execution/scalar_function.cpp.md) |
| `PageTypeName` | [page_layout.cpp:11](../../src/storage/page/page_layout.cpp#L11) | [page](reference/src/storage/page/page_layout.cpp.md) |
| `ParseDate` | [value_cast.cpp:192](../../src/common/value_cast.cpp#L192) | [page](reference/src/common/value_cast.cpp.md) |
| `ParseTimestamp` | [value_cast.cpp:197](../../src/common/value_cast.cpp#L197) | [page](reference/src/common/value_cast.cpp.md) |
| `ParseValue` | [value_cast.cpp:255](../../src/common/value_cast.cpp#L255) | [page](reference/src/common/value_cast.cpp.md) |
| `PlaceSlotImage` | [recovery_manager.cpp:149](../../src/recovery/recovery_manager.cpp#L149) | [page](reference/src/recovery/recovery_manager.cpp.md) |
| `Power` | [decimal.cpp:24](../../src/common/decimal.cpp#L24) | [page](reference/src/common/decimal.cpp.md) |
| `PrintBound` | [plan_printer.cpp:13](../../src/planner/plan_printer.cpp#L13) | [page](reference/src/planner/plan_printer.cpp.md) |
| `PrintChildren` | [plan_printer.cpp:163](../../src/planner/plan_printer.cpp#L163) | [page](reference/src/planner/plan_printer.cpp.md) |
| `PrintExpr` | [ast_printer.cpp:50](../../src/parser/ast_printer.cpp#L50) | [page](reference/src/parser/ast_printer.cpp.md) |
| `PrintHelp` | [main.cpp:65](../../tools/slate-cli/main.cpp#L65) | [page](reference/tools/slate-cli/main.cpp.md) |
| `PrintResult` | [main.cpp:20](../../tools/slate-cli/main.cpp#L20) | [page](reference/tools/slate-cli/main.cpp.md) |
| `PrintSelect` | [ast_printer.cpp:231](../../src/parser/ast_printer.cpp#L231) | [page](reference/src/parser/ast_printer.cpp.md) |
| `PrintTableRef` | [ast_printer.cpp:19](../../src/parser/ast_printer.cpp#L19) | [page](reference/src/parser/ast_printer.cpp.md) |
| `PrintUsage` | [main.cpp:35](../../tools/slate-dump/main.cpp#L35) | [page](reference/tools/slate-dump/main.cpp.md) |
| `PrintWindow` | [ast_printer.cpp:194](../../src/parser/ast_printer.cpp#L194) | [page](reference/src/parser/ast_printer.cpp.md) |
| `QuoteName` | [binder_constraints.cpp:32](../../src/planner/binder_constraints.cpp#L32) | [page](reference/src/planner/binder_constraints.cpp.md) |
| `RangeScan` | [btree_bench.cpp:135](../../benchmarks/micro/btree_bench.cpp#L135) | [page](reference/benchmarks/micro/btree_bench.cpp.md) |
| `Read` | [04_catalog_persistence.cpp:78](../../examples/04_catalog_persistence.cpp#L78) | [page](reference/examples/04_catalog_persistence.cpp.md) |
| `Read` | [decimal.cpp:145](../../src/common/decimal.cpp#L145) | [page](reference/src/common/decimal.cpp.md) |
| `ReadBestHeader` | [main.cpp:100](../../tools/slate-dump/main.cpp#L100) | [page](reference/tools/slate-dump/main.cpp.md) |
| `ReadBigEndian` | [key_codec.cpp:161](../../src/index/key_codec.cpp#L161) | [page](reference/src/index/key_codec.cpp.md) |
| `Remaining` | [stack_guard.cpp:39](../../src/common/stack_guard.cpp#L39) | [page](reference/src/common/stack_guard.cpp.md) |
| `Rename` | [binder_constraints.cpp:43](../../src/planner/binder_constraints.cpp#L43) | [page](reference/src/planner/binder_constraints.cpp.md) |
| `ReplacerPolicyName` | [replacer.cpp:9](../../src/buffer/replacer/replacer.cpp#L9) | [page](reference/src/buffer/replacer/replacer.cpp.md) |
| `Round` | [scalar_function.cpp:69](../../src/execution/scalar_function.cpp#L69) | [page](reference/src/execution/scalar_function.cpp.md) |
| `RoundDecimal` | [scalar_function.cpp:57](../../src/execution/scalar_function.cpp#L57) | [page](reference/src/execution/scalar_function.cpp.md) |
| `Run` | [table_heap_bench.cpp:57](../../benchmarks/micro/table_heap_bench.cpp#L57) | [page](reference/benchmarks/micro/table_heap_bench.cpp.md) |
| `RunCostSuite` | [replacer_bench.cpp:173](../../benchmarks/micro/replacer_bench.cpp#L173) | [page](reference/benchmarks/micro/replacer_bench.cpp.md) |
| `RunDml` | [executor.cpp:2115](../../src/execution/executor.cpp#L2115) | [page](reference/src/execution/executor.cpp.md) |
| `RunDotCommand` | [main.cpp:118](../../tools/slate-cli/main.cpp#L118) | [page](reference/tools/slate-cli/main.cpp.md) |
| `RunInsertScaling` | [btree_concurrency_bench.cpp:98](../../benchmarks/micro/btree_concurrency_bench.cpp#L98) | [page](reference/benchmarks/micro/btree_concurrency_bench.cpp.md) |
| `RunLookupScaling` | [btree_concurrency_bench.cpp:114](../../benchmarks/micro/btree_concurrency_bench.cpp#L114) | [page](reference/benchmarks/micro/btree_concurrency_bench.cpp.md) |
| `RunMixed` | [btree_concurrency_bench.cpp:136](../../benchmarks/micro/btree_concurrency_bench.cpp#L136) | [page](reference/benchmarks/micro/btree_concurrency_bench.cpp.md) |
| `RunSuite` | [replacer_bench.cpp:149](../../benchmarks/micro/replacer_bench.cpp#L149) | [page](reference/benchmarks/micro/replacer_bench.cpp.md) |
| `RunUncontendedCost` | [btree_concurrency_bench.cpp:82](../../benchmarks/micro/btree_concurrency_bench.cpp#L82) | [page](reference/benchmarks/micro/btree_concurrency_bench.cpp.md) |
| `ScalarFunctionName` | [plan_printer.cpp:172](../../src/planner/plan_printer.cpp#L172) | [page](reference/src/planner/plan_printer.cpp.md) |
| `SealPage` | [page_layout.cpp:60](../../src/storage/page/page_layout.cpp#L60) | [page](reference/src/storage/page/page_layout.cpp.md) |
| `Seconds` | [btree_concurrency_bench.cpp:28](../../benchmarks/micro/btree_concurrency_bench.cpp#L28) | [page](reference/benchmarks/micro/btree_concurrency_bench.cpp.md) |
| `Seconds` | [table_heap_bench.cpp:18](../../benchmarks/micro/table_heap_bench.cpp#L18) | [page](reference/benchmarks/micro/table_heap_bench.cpp.md) |
| `SetBit` | [tuple.cpp:34](../../src/storage/tuple/tuple.cpp#L34) | [page](reference/src/storage/tuple/tuple.cpp.md) |
| `SetOpName` | [parser.cpp:108](../../src/parser/parser.cpp#L108) | [page](reference/src/parser/parser.cpp.md) |
| `Simulate` | [replacer_bench.cpp:103](../../benchmarks/micro/replacer_bench.cpp#L103) | [page](reference/benchmarks/micro/replacer_bench.cpp.md) |
| `SlotStateName` | [slotted_page.cpp:19](../../src/storage/page/slotted_page.cpp#L19) | [page](reference/src/storage/page/slotted_page.cpp.md) |
| `SplitOrdinals` | [catalog.cpp:30](../../src/catalog/catalog.cpp#L30) | [page](reference/src/catalog/catalog.cpp.md) |
| `SplitPolicy` | [btree_bench.cpp:50](../../benchmarks/micro/btree_bench.cpp#L50) | [page](reference/benchmarks/micro/btree_bench.cpp.md) |
| `StackIsLow` | [stack_guard.cpp:49](../../src/common/stack_guard.cpp#L49) | [page](reference/src/common/stack_guard.cpp.md) |
| `StackRemaining` | [stack_guard.cpp:47](../../src/common/stack_guard.cpp#L47) | [page](reference/src/common/stack_guard.cpp.md) |
| `StatusCodeToString` | [status.cpp:11](../../src/common/status.cpp#L11) | [page](reference/src/common/status.cpp.md) |
| `StoreU16` | [page_layout.h:42](../../src/storage/page/page_layout.h#L42) | [page](reference/src/storage/page/page_layout.h.md) |
| `StoreU32` | [page_layout.h:43](../../src/storage/page/page_layout.h#L43) | [page](reference/src/storage/page/page_layout.h.md) |
| `StoreU64` | [page_layout.h:44](../../src/storage/page/page_layout.h#L44) | [page](reference/src/storage/page/page_layout.h.md) |
| `Substring` | [scalar_function.cpp:107](../../src/execution/scalar_function.cpp#L107) | [page](reference/src/execution/scalar_function.cpp.md) |
| `Subtract` | [decimal.cpp:61](../../src/common/decimal.cpp#L61) | [page](reference/src/common/decimal.cpp.md) |
| `SyncModeName` | [file_handle_posix.cpp:54](../../src/storage/disk/file_handle_posix.cpp#L54) | [page](reference/src/storage/disk/file_handle_posix.cpp.md) |
| `SysColumnsSchema` | [catalog.cpp:66](../../src/catalog/catalog.cpp#L66) | [page](reference/src/catalog/catalog.cpp.md) |
| `SysConstraintsSchema` | [catalog.cpp:94](../../src/catalog/catalog.cpp#L94) | [page](reference/src/catalog/catalog.cpp.md) |
| `SysIndexesSchema` | [catalog.cpp:79](../../src/catalog/catalog.cpp#L79) | [page](reference/src/catalog/catalog.cpp.md) |
| `SysTablesSchema` | [catalog.cpp:57](../../src/catalog/catalog.cpp#L57) | [page](reference/src/catalog/catalog.cpp.md) |
| `SysViewsSchema` | [catalog.cpp:108](../../src/catalog/catalog.cpp#L108) | [page](reference/src/catalog/catalog.cpp.md) |
| `TakeChar` | [value_cast.cpp:47](../../src/common/value_cast.cpp#L47) | [page](reference/src/common/value_cast.cpp.md) |
| `TakeDate` | [value_cast.cpp:53](../../src/common/value_cast.cpp#L53) | [page](reference/src/common/value_cast.cpp.md) |
| `TakeDigits` | [value_cast.cpp:35](../../src/common/value_cast.cpp#L35) | [page](reference/src/common/value_cast.cpp.md) |
| `TakeStatement` | [main.cpp:78](../../tools/slate-cli/main.cpp#L78) | [page](reference/tools/slate-cli/main.cpp.md) |
| `TestBit` | [tuple.cpp:31](../../src/storage/tuple/tuple.cpp#L31) | [page](reference/src/storage/tuple/tuple.cpp.md) |
| `Throughput` | [btree_concurrency_bench.cpp:67](../../benchmarks/micro/btree_concurrency_bench.cpp#L67) | [page](reference/benchmarks/micro/btree_concurrency_bench.cpp.md) |
| `Timestamp` | [main.cpp:59](../../tools/slate-dump/main.cpp#L59) | [page](reference/tools/slate-dump/main.cpp.md) |
| `ToDecimal` | [value_cast.cpp:82](../../src/common/value_cast.cpp#L82) | [page](reference/src/common/value_cast.cpp.md) |
| `Tokens` | [binder_constraints.cpp:28](../../src/planner/binder_constraints.cpp#L28) | [page](reference/src/planner/binder_constraints.cpp.md) |
| `TokenTypeName` | [lexer.cpp:81](../../src/parser/lexer.cpp#L81) | [page](reference/src/parser/lexer.cpp.md) |
| `TooLarge` | [decimal.cpp:94](../../src/common/decimal.cpp#L94) | [page](reference/src/common/decimal.cpp.md) |
| `ToSExpression` | [ast_printer.cpp:304](../../src/parser/ast_printer.cpp#L304) | [page](reference/src/parser/ast_printer.cpp.md) |
| `ToTrilean` | [expression_evaluator.cpp:20](../../src/execution/expression_evaluator.cpp#L20) | [page](reference/src/execution/expression_evaluator.cpp.md) |
| `TrileanAnd` | [expression_evaluator.cpp:109](../../src/execution/expression_evaluator.cpp#L109) | [page](reference/src/execution/expression_evaluator.cpp.md) |
| `TrileanNot` | [expression_evaluator.cpp:124](../../src/execution/expression_evaluator.cpp#L124) | [page](reference/src/execution/expression_evaluator.cpp.md) |
| `TrileanOr` | [expression_evaluator.cpp:117](../../src/execution/expression_evaluator.cpp#L117) | [page](reference/src/execution/expression_evaluator.cpp.md) |
| `TxnOutcomeName` | [recovery_manager.cpp:14](../../src/recovery/recovery_manager.cpp#L14) | [page](reference/src/recovery/recovery_manager.cpp.md) |
| `TxnStateName` | [transaction.cpp:15](../../src/concurrency/transaction.cpp#L15) | [page](reference/src/concurrency/transaction.cpp.md) |
| `TypeCeiling` | [value_cast.cpp:73](../../src/common/value_cast.cpp#L73) | [page](reference/src/common/value_cast.cpp.md) |
| `TypeFloor` | [value_cast.cpp:70](../../src/common/value_cast.cpp#L70) | [page](reference/src/common/value_cast.cpp.md) |
| `TypeName` | [value.cpp:38](../../src/common/value.cpp#L38) | [page](reference/src/common/value.cpp.md) |
| `TypeText` | [value.cpp:56](../../src/common/value.cpp#L56) | [page](reference/src/common/value.cpp.md) |
| `UnaryOpName` | [parse_expression.cpp:117](../../src/parser/parse_expression.cpp#L117) | [page](reference/src/parser/parse_expression.cpp.md) |
| `UndoHeapRecord` | [recovery_manager.cpp:156](../../src/recovery/recovery_manager.cpp#L156) | [page](reference/src/recovery/recovery_manager.cpp.md) |
| `UpperIndexBound` | [value_cast.cpp:414](../../src/common/value_cast.cpp#L414) | [page](reference/src/common/value_cast.cpp.md) |
| `Utf8Count` | [utf8.h:26](../../src/common/utf8.h#L26) | [page](reference/src/common/utf8.h.md) |
| `Utf8Length` | [utf8.h:15](../../src/common/utf8.h#L15) | [page](reference/src/common/utf8.h.md) |
| `Utf8Offset` | [utf8.h:33](../../src/common/utf8.h#L33) | [page](reference/src/common/utf8.h.md) |
| `Uuid` | [main.cpp:48](../../tools/slate-dump/main.cpp#L48) | [page](reference/tools/slate-dump/main.cpp.md) |
| `ValueText` | [value_cast.cpp:303](../../src/common/value_cast.cpp#L303) | [page](reference/src/common/value_cast.cpp.md) |
| `VarDataOffset` | [tuple.cpp:26](../../src/storage/tuple/tuple.cpp#L26) | [page](reference/src/storage/tuple/tuple.cpp.md) |
| `VarOffsetArrayOffset` | [tuple.cpp:23](../../src/storage/tuple/tuple.cpp#L23) | [page](reference/src/storage/tuple/tuple.cpp.md) |
| `VerifyPage` | [page_layout.cpp:66](../../src/storage/page/page_layout.cpp#L66) | [page](reference/src/storage/page/page_layout.cpp.md) |
| `WindowFunctionName` | [binder_window.cpp:49](../../src/planner/binder_window.cpp#L49) | [page](reference/src/planner/binder_window.cpp.md) |
| `Write` | [04_catalog_persistence.cpp:42](../../examples/04_catalog_persistence.cpp#L42) | [page](reference/examples/04_catalog_persistence.cpp.md) |
| `WriteDouble` | [decimal.cpp:208](../../src/common/decimal.cpp#L208) | [page](reference/src/common/decimal.cpp.md) |
| `Zero` | [decimal.cpp:34](../../src/common/decimal.cpp#L34) | [page](reference/src/common/decimal.cpp.md) |
