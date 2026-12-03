#pragma once

#include <cstdint>

// Lua 5.1 object layout, fixed for the engine's embedded VM. Values verified
// against the shipped binary (see docs/history/phase3-journal.md §13):
//   * the game's `lua_tolstring` (RVA 0x6B2FE0) has a string fast-path that
//     returns `TString+0x18` and reads the byte length from `TString+0x10`;
//   * the `CppCall` dispatcher (RVA 0x54A030) computes the argument count as
//     `(top - base) / 16`, pinning the `lua_State` stack fields.
//
// These are ABI constants (not addresses); they do not drift with the build.

namespace dbh {
namespace lua {

constexpr std::uintptr_t kTopOffset = 0x10;          // lua_State.top  (StkId)
constexpr std::uintptr_t kBaseOffset = 0x18;         // lua_State.base (StkId)
constexpr std::uintptr_t kStackLastOffset = 0x38;    // lua_State.stack_last (StkId)
constexpr std::uintptr_t kStackOffset = 0x40;        // lua_State.stack (StkId)
constexpr std::uintptr_t kTValueSize = 16;           // sizeof(TValue)
constexpr std::uintptr_t kTValueTypeOffset = 8;      // TValue.tt (int)
constexpr std::uintptr_t kTStringLenOffset = 0x10;   // TString.len (size_t)
constexpr std::uintptr_t kTStringDataOffset = 0x18;  // TString.data (char[])

constexpr std::uint32_t kTNil = 0u;
constexpr std::uint32_t kTBool = 1u;
constexpr std::uint32_t kTLightUserData = 2u;
constexpr std::uint32_t kTNumber = 3u;
constexpr std::uint32_t kTString = 4u;
constexpr std::uint32_t kTTable = 5u;
constexpr std::uint32_t kTFunction = 6u;
constexpr std::uint32_t kTUserData = 7u;
constexpr std::uint32_t kTThread = 8u;

// The engine's lua_Number is a 4-byte float, not a double: CppCall results and
// the bridge's own number reads (hooks.cpp FormatResult) assume the 32-bit type.
// Reading one as double yields garbage and a wrong stack stride.
using lua_Number = float;

}  // namespace lua
}  // namespace dbh
