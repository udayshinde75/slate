# ---------------------------------------------------------------------------
# slate_common  (layer L-)  -- depends on nothing
# ---------------------------------------------------------------------------
add_library(slate_common STATIC
  common/status.cpp
  common/value.cpp
  common/decimal.cpp
  common/stack_guard.cpp
  common/value_cast.cpp
  common/arena.cpp
  common/crc32c.cpp)

target_include_directories(slate_common
  PUBLIC  ${PROJECT_SOURCE_DIR}/include
  PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR})   # internal headers, for sibling modules

# The headers need C++20, so whatever links to Slate is compiled as C++20 too.
target_compile_features(slate_common PUBLIC cxx_std_20)

# Sanitizers are PUBLIC (they change linkage); warnings are PRIVATE so that
# consumers -- including tests -- set their own warning policy.
target_link_libraries(slate_common PUBLIC slate_sanitizers PRIVATE slate_warnings)

target_compile_definitions(slate_common PUBLIC
  SLATE_PAGE_SIZE=${SLATE_PAGE_SIZE}
  $<$<BOOL:${SLATE_DEBUG_INVARIANTS}>:SLATE_DEBUG_INVARIANTS>)

add_library(slate::common ALIAS slate_common)

# ---------------------------------------------------------------------------
# slate_storage  (layer L0)  -- depends on common
#
# PRIVATE linkage below the public seam is deliberate: it means a future
# slate_index target physically cannot reach storage internals transitively.
# The compiler enforces the layering rules from docs/design/01 section 1.
# ---------------------------------------------------------------------------
add_library(slate_storage STATIC
  storage/page/page_layout.cpp
  storage/disk/fault_injection.cpp
  storage/disk/file_handle_posix.cpp
  storage/disk/database_header.cpp
  storage/disk/disk_manager.cpp
  storage/page/slotted_page.cpp
  storage/tuple/tuple.cpp
  catalog/schema.cpp)

target_link_libraries(slate_storage PUBLIC slate_common PRIVATE slate_warnings)
add_library(slate::storage ALIAS slate_storage)

# ---------------------------------------------------------------------------
# slate_buffer  (layer L1)  -- depends on common, storage
# ---------------------------------------------------------------------------
add_library(slate_buffer STATIC
  buffer/buffer_pool_manager.cpp
  buffer/read_marks.cpp
  buffer/replacer/replacer.cpp
  buffer/replacer/lru_replacer.cpp
  buffer/replacer/clock_replacer.cpp
  buffer/replacer/lru_k_replacer.cpp)

target_link_libraries(slate_buffer PUBLIC slate_storage PRIVATE slate_warnings)
add_library(slate::buffer ALIAS slate_buffer)

# ---------------------------------------------------------------------------
# slate_table  (layer L3)  -- heap access method
# ---------------------------------------------------------------------------
add_library(slate_table STATIC storage/table/table_heap.cpp catalog/catalog.cpp)
target_link_libraries(slate_table PUBLIC slate_buffer slate_recovery PRIVATE slate_warnings)
add_library(slate::table ALIAS slate_table)

# ---------------------------------------------------------------------------
# slate_recovery  (layer L2a)  -- write-ahead log
# ---------------------------------------------------------------------------
add_library(slate_recovery STATIC
  recovery/log_record.cpp
  recovery/log_manager.cpp
  recovery/recovery_manager.cpp)

target_link_libraries(slate_recovery PUBLIC slate_buffer PRIVATE slate_warnings)
add_library(slate::recovery ALIAS slate_recovery)

# ---------------------------------------------------------------------------
# slate_index  (layer L3)  -- B+ tree access method
# ---------------------------------------------------------------------------
add_library(slate_index STATIC
  index/key_codec.cpp
  index/b_plus_tree_page.cpp
  index/b_plus_tree.cpp)

target_link_libraries(slate_index PUBLIC slate_table slate_recovery PRIVATE slate_warnings)
add_library(slate::index ALIAS slate_index)

# ---------------------------------------------------------------------------
# slate_concurrency  (layer L2b)  -- transactions and locking
# ---------------------------------------------------------------------------
add_library(slate_concurrency STATIC
  concurrency/transaction.cpp
  concurrency/lock_manager.cpp
  concurrency/transaction_manager.cpp
  concurrency/txn_lock_adapter.cpp)
target_link_libraries(slate_concurrency PUBLIC slate_table slate_recovery PRIVATE slate_warnings)
add_library(slate::concurrency ALIAS slate_concurrency)

# ---------------------------------------------------------------------------
# slate_engine  (layer L7)  -- lifetime, startup, recovery
# ---------------------------------------------------------------------------
add_library(slate_engine STATIC engine/engine.cpp)
target_link_libraries(slate_engine PUBLIC slate_table slate_recovery slate_concurrency slate_index PRIVATE slate_warnings)
add_library(slate::engine ALIAS slate_engine)

# ---------------------------------------------------------------------------
# slate_parser  (layer L6a)  -- PURE: text in, tokens/AST out.
#
# Depends only on slate_common. No catalog, no buffer pool, no I/O. That purity
# is what makes it fuzzable in isolation and testable without a database.
# ---------------------------------------------------------------------------
add_library(slate_parser STATIC
  parser/lexer.cpp
  parser/parser.cpp
  parser/parse_expression.cpp
  parser/ast_printer.cpp)
target_link_libraries(slate_parser PUBLIC slate_common PRIVATE slate_warnings)
add_library(slate::parser ALIAS slate_parser)

# ---------------------------------------------------------------------------
# slate_planner  (layer L6b)  -- binder: AST + catalog -> logical plan
# ---------------------------------------------------------------------------
add_library(slate_planner STATIC planner/binder.cpp planner/binder_constraints.cpp
  planner/binder_window.cpp
  planner/plan_printer.cpp
  planner/cost_model.cpp)
target_link_libraries(slate_planner PUBLIC slate_parser slate_table PRIVATE slate_warnings)
add_library(slate::planner ALIAS slate_planner)

# ---------------------------------------------------------------------------
# slate_execution  (layer L7)  -- Volcano-style operator tree
# ---------------------------------------------------------------------------
add_library(slate_execution STATIC
  execution/expression_evaluator.cpp
  execution/scalar_function.cpp
  execution/window_executor.cpp
  execution/executor.cpp)
target_link_libraries(slate_execution PUBLIC slate_planner slate_concurrency PRIVATE slate_warnings)
add_library(slate::execution ALIAS slate_execution)

# ---------------------------------------------------------------------------
# slate  (layer L8)  -- the public API. One class, four verbs.
# ---------------------------------------------------------------------------
add_library(slate STATIC api/database.cpp)
target_link_libraries(slate PUBLIC slate_execution slate_engine PRIVATE slate_warnings)
add_library(slate::slate ALIAS slate)
