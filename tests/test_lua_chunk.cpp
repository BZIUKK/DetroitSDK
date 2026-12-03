#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "check.h"
#include "lua_chunk.h"
#include "tests.h"

namespace {

// Builds a minimal Lua 5.1 binary chunk header plus the size_t-prefixed source
// name. `size_tag` selects the header's sizeof(size_t) field (4 or 8).
std::vector<char> BinaryChunk(std::uint8_t size_tag, const char* name) {
  const std::size_t name_len = std::strlen(name);
  const std::size_t len_bytes = size_tag == 8 ? 8 : 4;
  std::vector<char> buf(12 + len_bytes + name_len + 1, '\0');
  buf[0] = 0x1b;
  buf[1] = 'L';
  buf[2] = 'u';
  buf[3] = 'a';
  buf[4] = 0x51;  // version
  buf[5] = 0;     // format
  buf[6] = 1;     // endianness
  buf[7] = 4;     // sizeof(int)
  buf[8] = static_cast<char>(size_tag);
  buf[9] = 4;   // sizeof(Instruction)
  buf[10] = 4;  // sizeof(lua_Number)
  buf[11] = 0;  // integral flag

  const std::uint64_t stored = name_len + 1;  // includes the trailing NUL
  if (size_tag == 8) {
    std::memcpy(buf.data() + 12, &stored, sizeof(stored));
  } else {
    const std::uint32_t stored32 = static_cast<std::uint32_t>(stored);
    std::memcpy(buf.data() + 12, &stored32, sizeof(stored32));
  }
  std::memcpy(buf.data() + 12 + len_bytes, name, stored);
  return buf;
}

}  // namespace

void RunLuaChunkTests() {
  char name[64];
  bool binary = false;

  // The shipped VM uses a 4-byte size_t.
  const std::vector<char> four = BinaryChunk(4, "{996ef6cbd0b1d38d}GM fGestionOptions");
  CHECK(dbh::LuaChunkName(four.data(), four.size(), "ignored", name, sizeof(name), &binary));
  CHECK(binary);
  CHECK_EQ(std::string(name), std::string("{996ef6cbd0b1d38d}GM fGestionOptions"));

  // A chunk built with an 8-byte size_t must not shift the name offset.
  const std::vector<char> eight = BinaryChunk(8, "eight-byte name");
  CHECK(dbh::LuaChunkName(eight.data(), eight.size(), "ignored", name, sizeof(name), &binary));
  CHECK(binary);
  CHECK_EQ(std::string(name), std::string("eight-byte name"));

  // Text chunks fall back to the loader-supplied name and are not binary.
  CHECK(!dbh::LuaChunkName("return 1", 8, "=expr", name, sizeof(name), &binary));
  CHECK(!binary);
  CHECK_EQ(std::string(name), std::string("=expr"));

  // A signature with an unknown size_t width remains classified as binary but
  // leaves the name empty rather than reading at a bogus offset.
  std::vector<char> unknown = BinaryChunk(4, "x");
  unknown[8] = 16;
  CHECK(dbh::LuaChunkName(unknown.data(), unknown.size(), "ignored", name, sizeof(name), &binary));
  CHECK(binary);
  CHECK_EQ(std::string(name), std::string(""));

  // A truncated header is still a binary chunk, with no name.
  CHECK(dbh::LuaChunkName(four.data(), 8, "ignored", name, sizeof(name), &binary));
  CHECK(binary);
  CHECK_EQ(std::string(name), std::string(""));

  // Case-insensitive substring matching used by the trace and substitution
  // filters.
  CHECK(dbh::ContainsCaseInsensitive("fGestionOptions", "gestion"));
  CHECK(dbh::ContainsCaseInsensitive("ABC", "abc"));
  CHECK(!dbh::ContainsCaseInsensitive("ABC", "abd"));
  CHECK(dbh::ContainsCaseInsensitive("anything", ""));
}
