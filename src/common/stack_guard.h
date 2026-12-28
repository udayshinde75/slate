// How much stack the calling thread has left.
//
// Statements nest as deeply as whoever writes them likes, and parsing, binding and
// evaluating them all recurse. How deep is too deep depends on the thread: macOS
// gives the first one 8 MiB and every other 512 KiB. So the recursive functions
// ask, and report an error while there is still room to do so.
#pragma once

#include <cstddef>

namespace slate {

size_t StackRemaining() noexcept;

// True once three quarters of the stack is gone.
bool StackIsLow() noexcept;

}  // namespace slate
