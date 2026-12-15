// Lua 5.1 ABI access: the resolved C API pointers and the TValue stack helpers
// shared by the rest of the bridge. Kept in one small unit so the raw layout
// assumptions (lua_abi.h, docs/history/phase3-journal.md S13) are auditable in one place.
#include "lua_internal.h"

#include <cstdlib>
#include <cstring>

#include "process_util.h"

namespace dbh {

// Lua 5.1 C API, resolved from the version DB (see version_db.h).
using LuaTolStringFn = const char* (*)(void* L, int idx, std::size_t* len);
using LuaPushCClosureFn = void (*)(void* L, void* fn, int n);
using LuaLoadFn = int (*)(void* L, void* reader, void* data, const char* chunkname);
using LuaPCallFn = int (*)(void* L, int nargs, int nresults, int errfunc);
using LuaPushLStringFn = void (*)(void* L, const char* s, std::size_t len);

LuaTolStringFn g_tolstring = nullptr;
LuaPushCClosureFn g_pushcclosure = nullptr;
LuaLoadFn g_load = nullptr;
LuaPCallFn g_pcall = nullptr;
// Optional: the DBH.Audio text API. Without it the audio wrappers return empty
// strings (IsAvailable() is false) but the rest of the namespace still works.
LuaPushLStringFn g_pushlstring = nullptr;

// The engine exposes Lua 5.1's `lua_load` (RVA 0x6B4750) — the game inlines
// `luaL_loadbuffer` at its call sites, building a `LoadS` and passing lauxlib's
// `getS` reader. We mirror that: pull the source through our own `lua_Reader`
// over a `LoadS`, exactly as `luaL_loadbuffer` would.
struct LoadS {
  const char* s;
  std::size_t size;
};

static const char* DbhChunkReader(void* L, void* ud, std::size_t* sz) {
  (void)L;
  LoadS* ls = static_cast<LoadS*>(ud);
  if (ls->size == 0) return nullptr;  // EOF
  *sz = ls->size;
  ls->size = 0;
  return ls->s;
}

// Compile `src` onto the Lua stack (pushes the chunk function), like
// luaL_loadbuffer. Returns 0 on success, else leaves an error string on top.
int LoadChunk(void* L, const char* src, std::size_t len, const char* name) {
  LoadS ls{src, len};
  return g_load(L, reinterpret_cast<void*>(&DbhChunkReader), &ls, name);
}
HMODULE g_self = nullptr;
// --- lua_State stack helpers (Lua 5.1 ABI) ---------------------------------
//
// Every helper below treats a zero `base`/`top` as "not usable": SafeReadPtr
// succeeding only means the field was readable, not that the pointer it returned
// is one. Passing a non-lua_State here is a real failure mode - a recovered fault
// once handed the bridge a value the faulting engine frame had left in rbx, and
// the resulting `*(top + 8) = 0` with top == 0 killed the process
// (docs/history/phase3-journal.md S26.7).

int LuaGetTop(void* L) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  std::uintptr_t base = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top) || top == 0) return 0;
  if (!SafeReadPtr(s + lua::kBaseOffset, base) || base == 0) return 0;
  if (top <= base) return 0;
  return static_cast<int>((top - base) / lua::kTValueSize);
}

void LuaSetTop(void* L, int idx) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t base = 0;
  if (!SafeReadPtr(s + lua::kBaseOffset, base) || base == 0) return;
  *reinterpret_cast<std::uintptr_t*>(s + lua::kTopOffset) =
      base + static_cast<std::uintptr_t>(idx) * lua::kTValueSize;
}

// Direct TValue pushes (LuaPushNumber/LuaPushFunction) are only safe when the
// Lua stack has room; inside a C function Lua guarantees LUA_MINSTACK slots, but
// Tick() can also run from the frame dispatcher outside a C call. The guard
// validates the stack fields before the fast path and falls back to lua_load,
// which grows the stack itself, when anything looks off.
bool LuaHasStackRoom(void* L, int n) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0, last = 0, stack = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top) ||
      !SafeReadPtr(s + lua::kStackLastOffset, last) ||
      !SafeReadPtr(s + lua::kStackOffset, stack)) {
    return false;
  }
  if (top == 0 || last == 0 || stack == 0) return false;
  if (top < stack || last <= top) return false;
  if (last - stack > (std::uintptr_t{16} << 20)) return false;  // implausible stack
  return (last - top) > static_cast<std::uintptr_t>(n) * lua::kTValueSize;
}

// Hand-rolled lua_pushlightuserdata / lua_pushnil. The version DB carries only
// the four API entries DBHook needs for injection, and both of these are a
// single TValue write plus a `top` bump (the layout is pinned in lua_abi.h).
// Only ever called from inside a C function - where Lua guarantees
// LUA_MINSTACK free slots - and on the Lua thread, so no lock is involved.
bool LuaPushLightUserdata(void* L, std::uintptr_t p) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top) || top == 0) return false;
  *reinterpret_cast<std::uintptr_t*>(top) = p;
  *reinterpret_cast<std::uint32_t*>(top + lua::kTValueTypeOffset) = lua::kTLightUserData;
  *reinterpret_cast<std::uintptr_t*>(s + lua::kTopOffset) = top + lua::kTValueSize;
  return true;
}

bool LuaPushNil(void* L) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top) || top == 0) return false;
  *reinterpret_cast<std::uint32_t*>(top + lua::kTValueTypeOffset) = lua::kTNil;
  *reinterpret_cast<std::uintptr_t*>(s + lua::kTopOffset) = top + lua::kTValueSize;
  return true;
}

// Hand-rolled lua_pushboolean, same shape as LuaPushNil.
bool LuaPushBool(void* L, bool v) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top) || top == 0) return false;
  *reinterpret_cast<int*>(top) = v ? 1 : 0;
  *reinterpret_cast<std::uint32_t*>(top + lua::kTValueTypeOffset) = lua::kTBool;
  *reinterpret_cast<std::uintptr_t*>(s + lua::kTopOffset) = top + lua::kTValueSize;
  return true;
}

// lua_pushlstring, when the version entry resolved. Pushing nil on an
// unresolved anchor keeps the audio wrappers callable (they treat a non-string
// result as empty) rather than raising inside a mod callback.
bool LuaPushString(void* L, const char* s, std::size_t n) {
  if (g_pushlstring == nullptr) return LuaPushNil(L);
  g_pushlstring(L, s, n);
  return true;
}

bool LuaPushString(void* L, const std::string& s) {
  return LuaPushString(L, s.data(), s.size());
}

std::uintptr_t ParseHex(const char* s) {
  if (s == nullptr) return 0;
  while (*s == ' ' || *s == '\t') ++s;
  char* end = nullptr;
  const unsigned long long v = std::strtoull(s, &end, 16);
  if (end == s) return 0;
  return static_cast<std::uintptr_t>(v);
}

// Error message currently on top of the stack (or a placeholder).
const char* TopError(void* L) {
  if (g_tolstring == nullptr) return "(no lua_tolstring)";
  const char* s = g_tolstring(L, -1, nullptr);
  return (s != nullptr) ? s : "(non-string error)";
}
bool LuaArgPtr(void* L, int idx, std::uintptr_t& out) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t base = 0;
  if (!SafeReadPtr(s + lua::kBaseOffset, base) || base == 0) return false;
  const std::uintptr_t slot =
      base + static_cast<std::uintptr_t>(idx - 1) * lua::kTValueSize;
  std::uint32_t tt = 0;
  if (!SafeReadU32(slot + lua::kTValueTypeOffset, tt)) return false;
  if (tt == lua::kTLightUserData || tt == lua::kTUserData) {
    std::uintptr_t p = 0;
    if (!SafeReadPtr(slot, p)) return false;
    out = p;
    return true;
  }
  if (tt == lua::kTNumber) {
    float f = 0.0f;
    std::uint32_t bits = 0;
    if (!SafeReadU32(slot, bits)) return false;
    std::memcpy(&f, &bits, sizeof(f));
    out = static_cast<std::uintptr_t>(f);
    return true;
  }
  return false;
}

bool LuaArgNum(void* L, int idx, float& out) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t base = 0;
  if (!SafeReadPtr(s + lua::kBaseOffset, base) || base == 0) return false;
  const std::uintptr_t slot =
      base + static_cast<std::uintptr_t>(idx - 1) * lua::kTValueSize;
  std::uint32_t tt = 0;
  if (!SafeReadU32(slot + lua::kTValueTypeOffset, tt)) return false;
  if (tt == lua::kTNumber) {
    std::uint32_t bits = 0;
    if (!SafeReadU32(slot, bits)) return false;
    std::memcpy(&out, &bits, sizeof(out));
    return true;
  }
  // Numbers that arrived as strings ("0.5") still parse through lua_tolstring.
  if (tt == lua::kTString && g_tolstring != nullptr) {
    const char* txt = g_tolstring(L, idx, nullptr);
    if (txt == nullptr) return false;
    char* end = nullptr;
    const double v = std::strtod(txt, &end);
    if (end == txt) return false;
    out = static_cast<float>(v);
    return true;
  }
  return false;
}

// Hand-rolled lua_pushnumber for the engine's 4-byte lua_Number.
bool LuaPushNumber(void* L, float v) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top) || top == 0) return false;
  std::memcpy(reinterpret_cast<void*>(top), &v, sizeof(v));
  *reinterpret_cast<std::uint32_t*>(top + lua::kTValueTypeOffset) = lua::kTNumber;
  *reinterpret_cast<std::uintptr_t*>(s + lua::kTopOffset) = top + lua::kTValueSize;
  return true;
}

// Hand-rolled push for a function already known to be reachable from Lua (the
// cached tick chunk). Like the other TValue helpers this is only used inside a
// C function on the Lua thread; the caller must keep the object anchored.
bool LuaPushFunction(void* L, void* fn) {
  if (fn == nullptr) return false;
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top) || top == 0) return false;
  *reinterpret_cast<void**>(top) = fn;
  *reinterpret_cast<std::uint32_t*>(top + lua::kTValueTypeOffset) = lua::kTFunction;
  *reinterpret_cast<std::uintptr_t*>(s + lua::kTopOffset) = top + lua::kTValueSize;
  return true;
}
// Number of arguments the engine passed to this C closure.
int LuaArgCount(void* L) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  std::uintptr_t base = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top) || !SafeReadPtr(s + lua::kBaseOffset, base)) return 0;
  if (top <= base) return 0;
  const auto n = static_cast<int>((top - base) / lua::kTValueSize);
  return (n > 0) ? n : 0;
}

bool LuaPushPtrOrNil(void* L, std::uintptr_t p) {
  if (p == 0) return LuaPushNil(L);
  return LuaPushLightUserdata(L, p);
}

}  // namespace dbh
