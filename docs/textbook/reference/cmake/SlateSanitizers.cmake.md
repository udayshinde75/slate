# `cmake/SlateSanitizers.cmake`

**Why it exists.** Makes the target `slate_sanitizers`, which passes `-fsanitize=…` to compiler *and* linker. `slate_common` links to it `PUBLIC`, so everything built on it, tests included, gets the same flags; mixing would give false reports. It refuses address and thread sanitizer together, since both want to manage the same memory.
