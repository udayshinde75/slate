#pragma once

#include <cstdint>

namespace slate {

// What happens to the rows that refer to one that is deleted or renumbered. The
// numbers are stored on disk.
enum class ForeignKeyAction : uint8_t { kNoAction, kRestrict, kCascade, kSetNull, kSetDefault };

}  // namespace slate
