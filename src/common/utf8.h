// Characters in UTF-8 text.
//
// SQL counts characters, not bytes: LENGTH('é') is 1, `_` in a LIKE pattern
// matches one of them, and VARCHAR(5) holds five. Malformed text is not an
// error here -- each stray byte counts as a character, so nothing reads past
// the end or loops.
#pragma once

#include <cstddef>
#include <string_view>

namespace slate {

// Bytes taken by the character starting at `at`. Precondition: at < text.size().
inline size_t Utf8Length(std::string_view text, size_t at) noexcept {
  const auto lead = static_cast<unsigned char>(text[at]);
  const size_t expected = lead < 0xC0 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
  size_t length = 1;
  while (length < expected && at + length < text.size() &&
         (static_cast<unsigned char>(text[at + length]) & 0xC0) == 0x80) {
    ++length;
  }
  return length;
}

inline size_t Utf8Count(std::string_view text) noexcept {
  size_t count = 0;
  for (size_t at = 0; at < text.size(); at += Utf8Length(text, at)) ++count;
  return count;
}

// The byte offset of character `index`, or text.size() if there are fewer.
inline size_t Utf8Offset(std::string_view text, size_t index) noexcept {
  size_t at = 0;
  while (index > 0 && at < text.size()) {
    at += Utf8Length(text, at);
    --index;
  }
  return at;
}

}  // namespace slate
