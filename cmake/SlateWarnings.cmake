# INTERFACE target carrying the project's warning policy.
add_library(slate_warnings INTERFACE)

target_compile_options(slate_warnings INTERFACE
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:
    -Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor -Wold-style-cast
    -Wcast-align -Woverloaded-virtual -Wconversion -Wsign-conversion
    -Wnull-dereference -Wdouble-promotion -Wimplicit-fallthrough>
  )

# Warnings are errors only in CI, so local exploration stays pleasant.
if(SLATE_CI)
  target_compile_options(slate_warnings INTERFACE -Werror)
endif()
