include(FetchContent)

FetchContent_Declare(googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG        v1.15.2
  GIT_SHALLOW    TRUE)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

include(GoogleTest)

# One binary per module keeps link times low and failures localised.
function(slate_add_test name)
  add_executable(${name} ${ARGN})
  target_link_libraries(${name} PRIVATE slate_common slate_storage slate_buffer slate_table slate_index slate_recovery slate_concurrency slate_engine slate_parser slate_planner slate_execution GTest::gtest_main)
  # Test code gets a lighter warning policy than the library: -Wconversion on
  # literal-heavy test data produces noise that hides real failures.
  target_compile_options(${name} PRIVATE -Wall -Wextra)
  # PRE_TEST defers enumeration to test time. Required when cross-compiling:
  # build-time discovery would have to run an aarch64 binary on the build host.
  gtest_discover_tests(${name}
    PROPERTIES LABELS unit
    DISCOVERY_TIMEOUT 30
    DISCOVERY_MODE PRE_TEST)
endfunction()

slate_add_test(status_test      unit/common/status_test.cpp)
slate_add_test(arena_test       unit/common/arena_test.cpp)
slate_add_test(crc32c_test      unit/common/crc32c_test.cpp)
slate_add_test(file_handle_test unit/storage/file_handle_test.cpp)
slate_add_test(page_layout_test  unit/storage/page_layout_test.cpp)
slate_add_test(disk_manager_test unit/storage/disk_manager_test.cpp)
slate_add_test(replacer_test     unit/buffer/replacer_test.cpp)
slate_add_test(buffer_pool_test  unit/buffer/buffer_pool_test.cpp)
slate_add_test(tuple_test        unit/storage/tuple_test.cpp)
slate_add_test(slotted_page_test unit/storage/slotted_page_test.cpp)
slate_add_test(table_heap_test   unit/storage/table_heap_test.cpp)
slate_add_test(catalog_test      unit/catalog/catalog_test.cpp)
slate_add_test(key_codec_test    unit/index/key_codec_test.cpp)
slate_add_test(log_manager_test  unit/recovery/log_manager_test.cpp)
slate_add_test(crash_matrix_test recovery/crash_matrix_test.cpp)
slate_add_test(analysis_test     unit/recovery/analysis_test.cpp)
slate_add_test(redo_test         unit/recovery/redo_test.cpp)
slate_add_test(recovery_e2e_test unit/recovery/recovery_e2e_test.cpp)
slate_add_test(undo_test         unit/recovery/undo_test.cpp)
slate_add_test(auto_recovery_test recovery/auto_recovery_test.cpp)
slate_add_test(index_crash_test  recovery/index_crash_test.cpp)
target_link_libraries(index_crash_test PRIVATE slate)   # drives SQL through the facade
slate_add_test(rollback_test     unit/api/rollback_test.cpp)
target_link_libraries(rollback_test PRIVATE slate)
slate_add_test(sql_correctness_test unit/api/sql_correctness_test.cpp)
target_link_libraries(sql_correctness_test PRIVATE slate)
slate_add_test(constraints_test  unit/api/constraints_test.cpp)
target_link_libraries(constraints_test PRIVATE slate)
target_compile_definitions(constraints_test PRIVATE
  SLATE_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
slate_add_test(window_test       unit/api/window_test.cpp)
target_link_libraries(window_test PRIVATE slate)
slate_add_test(btree_concurrency_test stress/btree_concurrency_test.cpp)
slate_add_test(crash_connections_test stress/crash_connections_test.cpp)
target_link_libraries(crash_connections_test PRIVATE slate)
slate_add_test(lexer_test        unit/parser/lexer_test.cpp)
slate_add_test(parser_test       unit/parser/parser_test.cpp)
slate_add_test(binder_test       unit/planner/binder_test.cpp)
slate_add_test(cost_model_test   unit/planner/cost_model_test.cpp)
slate_add_test(executor_test     unit/execution/executor_test.cpp)
slate_add_test(lock_manager_test unit/concurrency/lock_manager_test.cpp)
slate_add_test(deadlock_test     unit/concurrency/deadlock_test.cpp)
slate_add_test(txn_manager_test  unit/concurrency/transaction_manager_test.cpp)
slate_add_test(isolation_test    unit/concurrency/isolation_test.cpp)
slate_add_test(b_plus_tree_test  unit/index/b_plus_tree_test.cpp)

if(SLATE_BUILD_TOOLS)
  add_test(NAME slate_cli_version COMMAND slate-cli --version)
  set_tests_properties(slate_cli_version PROPERTIES
    PASS_REGULAR_EXPRESSION "^slate ${PROJECT_VERSION}\n$")
endif()
