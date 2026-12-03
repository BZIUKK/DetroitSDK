#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace dbh {

inline char AsciiLower(char c) {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

inline bool ContainsCaseInsensitive(const char* hay, const char* needle) {
  if (needle == nullptr || needle[0] == '\0') return true;
  if (hay == nullptr) return false;
  for (; *hay != '\0'; ++hay) {
    const char* h = hay;
    const char* n = needle;
    while (*h != '\0' && *n != '\0' && AsciiLower(*h) == AsciiLower(*n)) {
      ++h;
      ++n;
    }
    if (*n == '\0') return true;
  }
  return false;
}

// Extracts the source name from a Lua 5.1 binary chunk. The engine's VM uses a
// 4-byte size_t, but the chunk header stores its own width at src[8]; honor it
// so a chunk built with 8-byte size_t cannot shift the name length/offset.
//
// Returns true when `src` begins with the Lua signature (even if the name is
// malformed or empty). Returns false for a text chunk, copying `chunkname` into
// `name` as the loader supplied it. `binary` (optional) receives the signature
// test result.
inline bool LuaChunkName(const char* src, std::size_t len, const char* chunkname,
                         char* name, std::size_t cap, bool* binary) {
  if (name == nullptr || cap == 0) return false;
  name[0] = '\0';
  const bool is_binary = src != nullptr && len >= 4 &&
                         static_cast<unsigned char>(src[0]) == 0x1b && src[1] == 'L' &&
                         src[2] == 'u' && src[3] == 'a';
  if (binary != nullptr) *binary = is_binary;
  if (!is_binary) {
    if (chunkname != nullptr) std::snprintf(name, cap, "%s", chunkname);
    return false;
  }

  // Header: signature(4), version, format, endian, sizeof(int), sizeof(size_t),
  // sizeof(Instruction), sizeof(lua_Number), integral -- 12 bytes total. The
  // stored source length follows the header and includes the trailing NUL.
  if (len < 12) return true;
  const std::uint8_t size_tag = static_cast<std::uint8_t>(src[8]);
  std::uint64_t stored = 0;
  std::size_t offset = 0;
  if (size_tag == 8) {
    if (len < 20) return true;
    std::memcpy(&stored, src + 12, sizeof(stored));
    offset = 20;
  } else if (size_tag == 4) {
    if (len < 16) return true;
    std::uint32_t stored32 = 0;
    std::memcpy(&stored32, src + 12, sizeof(stored32));
    stored = stored32;
    offset = 16;
  } else {
    return true;  // Unknown size_t width: leave the name empty.
  }
  if (stored == 0 || offset > len || stored > len - offset) return true;
  const std::size_t copy =
      stored < cap ? static_cast<std::size_t>(stored) : static_cast<std::size_t>(cap - 1);
  std::memcpy(name, src + offset, copy);
  name[copy] = '\0';
  return true;
}

}  // namespace dbh
