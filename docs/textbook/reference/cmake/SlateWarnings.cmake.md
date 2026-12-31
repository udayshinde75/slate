# `cmake/SlateWarnings.cmake`

**Why it exists.** The list of warnings. Linked `PRIVATE`, so programs that use Slate are not affected.

The most useful for a database: `-Wconversion` and `-Wsign-conversion` (a number silently cut off), `-Wold-style-cast`, `-Wshadow`. **They did not find R-3**, since there a `static_cast<uint16_t>` says "I know what I am doing". A cast silences the warning, not the mistake.

`-Werror` only in CI: a newer compiler should not prevent anyone from building.
