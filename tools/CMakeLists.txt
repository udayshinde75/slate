add_executable(slate-dump slate-dump/main.cpp)
target_link_libraries(slate-dump PRIVATE slate_storage slate_common slate_warnings)

add_executable(slate-cli slate-cli/main.cpp)
target_link_libraries(slate-cli PRIVATE slate slate_warnings)
