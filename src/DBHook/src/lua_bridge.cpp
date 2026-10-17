#include "lua_bridge.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "guard.h"
#include "hooks.h"
#include "dbh_version.h"
#include "log.h"
#include "lua_abi.h"
#include "process_util.h"
#include "runtime.h"

namespace dbh {
namespace {

// Lua 5.1 C API, resolved from the version DB (see version_db.h).
using LuaTolStringFn = const char* (*)(void* L, int idx, std::size_t* len);
using LuaPushCClosureFn = void (*)(void* L, void* fn, int n);
using LuaLoadFn = int (*)(void* L, void* reader, void* data, const char* chunkname);
using LuaPCallFn = int (*)(void* L, int nargs, int nresults, int errfunc);

LuaTolStringFn g_tolstring = nullptr;
LuaPushCClosureFn g_pushcclosure = nullptr;
LuaLoadFn g_load = nullptr;
LuaPCallFn g_pcall = nullptr;

// The engine exposes Lua 5.1's `lua_load` (RVA 0x6B4750) — the game inlines
// `luaL_loadbuffer` at its call sites, building a `LoadS` and passing lauxlib's
// `getS` reader. We mirror that: pull the source through our own `lua_Reader`
// over a `LoadS`, exactly as `luaL_loadbuffer` would.
struct LoadS {
  const char* s;
  std::size_t size;
};

extern "C" const char* DbhChunkReader(void* L, void* ud, std::size_t* sz) {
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
bool g_bound = false;
bool g_bootstrapped = false;
std::uint64_t g_last_tick_frame = 0;
int g_in_tick = 0;

// Captured at bootstrap: the VM we injected into, and the thread that owns it.
void* g_main_state = nullptr;
DWORD g_lua_thread = 0;
// Set to 1 the first time a frame tick runs on the Lua thread; until then the
// CppCall path keeps ticking (fallback cadence).
int g_frame_tick_active = 0;
int g_thread_warned = 0;

// --- lua_State stack helpers (Lua 5.1 ABI) ---------------------------------

int LuaGetTop(void* L) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  std::uintptr_t base = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top)) return 0;
  if (!SafeReadPtr(s + lua::kBaseOffset, base)) return 0;
  if (top <= base) return 0;
  return static_cast<int>((top - base) / lua::kTValueSize);
}

void LuaSetTop(void* L, int idx) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t base = 0;
  if (!SafeReadPtr(s + lua::kBaseOffset, base)) return;
  *reinterpret_cast<std::uintptr_t*>(s + lua::kTopOffset) =
      base + static_cast<std::uintptr_t>(idx) * lua::kTValueSize;
}

// Hand-rolled lua_pushlightuserdata / lua_pushnil. The version DB carries only
// the four API entries DBHook needs for injection, and both of these are a
// single TValue write plus a `top` bump (the layout is pinned in lua_abi.h).
// Only ever called from inside a C function - where Lua guarantees
// LUA_MINSTACK free slots - and on the Lua thread, so no lock is involved.
bool LuaPushLightUserdata(void* L, std::uintptr_t p) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top)) return false;
  *reinterpret_cast<std::uintptr_t*>(top) = p;
  *reinterpret_cast<std::uint32_t*>(top + lua::kTValueTypeOffset) = lua::kTLightUserData;
  *reinterpret_cast<std::uintptr_t*>(s + lua::kTopOffset) = top + lua::kTValueSize;
  return true;
}

bool LuaPushNil(void* L) {
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t top = 0;
  if (!SafeReadPtr(s + lua::kTopOffset, top)) return false;
  *reinterpret_cast<std::uint32_t*>(top + lua::kTValueTypeOffset) = lua::kTNil;
  *reinterpret_cast<std::uintptr_t*>(s + lua::kTopOffset) = top + lua::kTValueSize;
  return true;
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

// --- DBH.Log(msg, ...) — C function exposed to Lua --------------------------

int LuaDbhLog(void* L) {
  const int n = LuaGetTop(L);
  char line[512];
  std::size_t used = 0;
  for (int i = 1; i <= n && used + 1 < sizeof(line); ++i) {
    if (i > 1 && used + 1 < sizeof(line)) line[used++] = ' ';
    std::size_t len = 0;
    const char* s = (g_tolstring != nullptr) ? g_tolstring(L, i, &len) : nullptr;
    if (s != nullptr) {
      const std::size_t c = (len > 320) ? 320 : len;
      for (std::size_t k = 0; k < c && used + 1 < sizeof(line); ++k) {
        const unsigned char ch = static_cast<unsigned char>(s[k]);
        line[used++] = (ch >= 0x20 && ch < 0x7f) ? static_cast<char>(ch) : '.';
      }
    } else {
      const char* t = "<value>";
      for (; *t != '\0' && used + 1 < sizeof(line); ++t) line[used++] = *t;
    }
  }
  line[used] = '\0';
  LogInfo("[lua] %s", line);
  return 0;
}

// --- DBH.Handle(hex) / DBH.OwnerFor(serviceHex, name) -----------------------
// The engine's Lua holds its service and object references as *lightuserdata*,
// and the CppCall bridge expects exactly that, so a mod cannot pass a number or
// a string where a handle is wanted. These two C functions are how a mod turns
// the addresses DBHook observed into a handle the engine will accept:
//   * Handle()   - a service address (from the census / class map);
//   * OwnerFor() - the owner object the engine itself passed for that variable,
//                  never a value we made up.

int LuaDbhHandle(void* L) {
  const char* s = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  const std::uintptr_t p = ParseHex(s);
  if (p == 0) return LuaPushNil(L) ? 1 : 0;
  return LuaPushLightUserdata(L, p) ? 1 : 0;
}

// Once per (service, variable, owner), record the exact pointer a mod was given.
// The read path hands the engine a raw pointer, so if a session ever faults
// inside CppCall again, the last handout line in the log says whether it was one
// of ours and which object it was.
constexpr int kMaxHandoutLogs = 64;
struct HandoutLog {
  std::uintptr_t service;
  std::uintptr_t owner;
  char name[80];
};
HandoutLog g_handout_logs[kMaxHandoutLogs];
int g_handout_log_count = 0;

void LogOwnerHandout(std::uintptr_t service, const char* name, std::uintptr_t owner) {
  if (name == nullptr) return;
  for (int i = 0; i < g_handout_log_count; ++i) {
    if (g_handout_logs[i].service == service && g_handout_logs[i].owner == owner &&
        std::strcmp(g_handout_logs[i].name, name) == 0) {
      return;
    }
  }
  if (g_handout_log_count >= kMaxHandoutLogs) return;
  HandoutLog& h = g_handout_logs[g_handout_log_count++];
  h.service = service;
  h.owner = owner;
  std::snprintf(h.name, sizeof(h.name), "%s", name);
  LogInfo("lua_bridge: owner handout svc=0x%llx name=\"%s\" owner=0x%llx",
          static_cast<unsigned long long>(service), name,
          static_cast<unsigned long long>(owner));
}

int LuaDbhOwnerFor(void* L) {
  const char* svc_s = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  const char* name = (g_tolstring != nullptr) ? g_tolstring(L, 2, nullptr) : nullptr;
  const std::uintptr_t svc = ParseHex(svc_s);
  std::uintptr_t owner = 0;
  const char* method = nullptr;
  // HookVarOwnerLookup refuses a binding the engine has not used recently or
  // whose object no longer looks alive, so a mod can never be handed a pointer
  // the engine would fault on (S21).
  if (svc == 0 || name == nullptr || !HookVarOwnerLookup(svc, name, &owner, &method) ||
      owner == 0) {
    return LuaPushNil(L) ? 1 : 0;
  }
  LogOwnerHandout(svc, name, owner);
  return LuaPushLightUserdata(L, owner) ? 1 : 0;
}

// --- Bootstrap / tick -------------------------------------------------------

// Defines the DBH namespace in Lua. The pushed C functions arrive as `...`
// (Log, Handle, OwnerFor).
const char* const kBootSrc =
    "local log, handle, ownerfor = ...\n"
    "DBH = DBH or {}\n"
    "DBH.Log = log\n"
    "DBH.Handle = handle\n"
    "DBH.OwnerFor = ownerfor\n"
    "DBH.version = '" DBHOOK_VERSION_STRING "'\n"
    "DBH._mods = DBH._mods or {}\n"
    "DBH._owners = DBH._owners or {}\n"
    "function DBH.OnFrame(fn)\n"
    "  if type(fn) == 'function' then\n"
    "    DBH._mods[#DBH._mods + 1] = fn\n"
    "    return #DBH._mods\n"
    "  end\n"
    "  return nil\n"
    "end\n"
    // Reading. The engine records which object owns each variable when the game
    // itself reads or writes it; DBH._owners (republished from C++ every few
    // seconds) says which service and owner that was, and both the service and
    // the owner are handed back as handles the engine will accept.
    //
    // An owner is only in that table while the engine is still using the object
    // behind it: a scene change frees the old objects, and passing a freed owner
    // to the engine faults it (S21). So a name stops resolving when the game
    // stops touching it, and starts again when the game touches it again.
    "local GETTERS = { 'GetVariableInt', 'GetVariableBool', 'GetVariableFloat',"
    " 'GetVariableString' }\n"
    "local function getter_for(m)\n"
    "  if type(m) ~= 'string' then return nil end\n"
    "  local g = m:gsub('^Set', 'Get'):gsub('^Add', 'Get')\n"
    "  if g:match('^GetVariable') then return g end\n"
    "  return nil\n"
    "end\n"
    "function DBH.OwnerOf(name)\n"
    "  if type(name) ~= 'string' then return nil end\n"
    "  for svcHex, vars in pairs(DBH._owners or {}) do\n"
    "    local e = vars[name]\n"
    "    if e then return svcHex, e.owner, e.method, e.hits end\n"
    "  end\n"
    "  return nil\n"
    "end\n"
    "function DBH.GetVariable(name)\n"
    "  if type(name) ~= 'string' then return nil, 'name must be a string' end\n"
    "  for svcHex, vars in pairs(DBH._owners or {}) do\n"
    "    local e = vars[name]\n"
    "    if e then\n"
    "      local svc = DBH.Handle(svcHex)\n"
    "      local owner = DBH.OwnerFor(svcHex, name)\n"
    "      if svc and owner then\n"
    "        local order = {}\n"
    "        local first = getter_for(e.method)\n"
    "        if first then order[#order + 1] = first end\n"
    "        for i = 1, #GETTERS do order[#order + 1] = GETTERS[i] end\n"
    "        for i = 1, #order do\n"
    "          local ok, v = pcall(CppCall, svc, order[i], name, owner)\n"
    "          if ok and v ~= nil then return v, svcHex, order[i] end\n"
    "        end\n"
    "      end\n"
    "    end\n"
    "  end\n"
    "  return nil, 'unknown variable (no live observed owner)'\n"
    "end\n"
    "function DBH.HasVariable(name)\n"
    "  local svcHex = DBH.OwnerOf(name)\n"
    "  if not svcHex then return false end\n"
    "  local svc, owner = DBH.Handle(svcHex), DBH.OwnerFor(svcHex, name)\n"
    "  if not svc or not owner then return false end\n"
    "  local ok, v = pcall(CppCall, svc, 'HasVariable', name, owner)\n"
    "  return (ok and v) and true or false\n"
    "end\n"
    // Writing. Same observed owner and the arity the census saw the game use
    // ((str,num,lud) / (str,bool,lud) / (str,str,lud)); the setter is chosen
    // from the Lua value's type.
    "function DBH.SetVariable(name, value)\n"
    "  local svcHex = DBH.OwnerOf(name)\n"
    "  if not svcHex then return false, 'unknown variable (no live observed owner)' end\n"
    "  local svc, owner = DBH.Handle(svcHex), DBH.OwnerFor(svcHex, name)\n"
    "  if not svc or not owner then return false, 'no handle' end\n"
    "  local t, m = type(value), nil\n"
    "  if t == 'boolean' then m = 'SetVariableBool'\n"
    "  elseif t == 'number' then\n"
    "    if value == math.floor(value) then m = 'SetVariableInt'\n"
    "    else m = 'SetVariableFloat' end\n"
    "  elseif t == 'string' then m = 'SetVariableString'\n"
    "  else return false, 'unsupported value type: ' .. t end\n"
    "  local ok, e = pcall(CppCall, svc, m, name, value, owner)\n"
    "  if ok then return true, m end\n"
    "  return false, tostring(e)\n"
    "end\n"
    // The owner-less global store (GS_GLOBAL_VARIABLES) takes just the name, and
    // only has a value once the game has added it.
    "function DBH.GlobalVariable(name)\n"
    "  local svc = DBH.Handle('0x83b95ca0')\n"
    "  if not svc then return nil end\n"
    "  local ok, v = pcall(CppCall, svc, 'GetVariableInt', name)\n"
    "  if ok and v ~= nil then return v end\n"
    "  return nil\n"
    "end\n"
    "return true\n";

bool Bootstrap(void* L) {
  const int top0 = LuaGetTop(L);
  const std::size_t sz = std::strlen(kBootSrc);
  if (LoadChunk(L, kBootSrc, sz, "=dbh_boot") != 0) {
    LogError("lua_bridge: bootstrap load failed: %s", TopError(L));
    LuaSetTop(L, top0);
    return false;
  }
  g_pushcclosure(L, reinterpret_cast<void*>(&LuaDbhLog), 0);
  g_pushcclosure(L, reinterpret_cast<void*>(&LuaDbhHandle), 0);
  g_pushcclosure(L, reinterpret_cast<void*>(&LuaDbhOwnerFor), 0);
  if (g_pcall(L, 3, 0, 0) != 0) {
    LogError("lua_bridge: bootstrap call failed: %s", TopError(L));
    LuaSetTop(L, top0);
    return false;
  }
  LuaSetTop(L, top0);
  return true;
}

void Tick(void* L, std::uint64_t frame) {
  if (g_in_tick != 0) return;
  const int top0 = LuaGetTop(L);
  char src[512];
  // Every registered callback is isolated in its own pcall, and a failing one is
  // reported once per session (not once per frame).
  std::snprintf(src, sizeof(src),
                "if DBH and DBH._mods then "
                "local f=%llu local n=#DBH._mods "
                "DBH._errs = DBH._errs or {} "
                "for i=1,n do local ok,e=pcall(DBH._mods[i],f) "
                "if not ok and not DBH._errs[i] then "
                "DBH._errs[i]=true "
                "DBH.Log('DBH.OnFrame callback '..i..' error (reported once): '..tostring(e)) "
                "end end end",
                static_cast<unsigned long long>(frame));
  if (LoadChunk(L, src, std::strlen(src), "=dbh_tick") == 0) {
    ++g_in_tick;
    const int rc = g_pcall(L, 0, 0, 0);
    --g_in_tick;
    if (rc != 0) {
      LogError("lua_bridge: DBH._tick error: %s", TopError(L));
    }
  }
  LuaSetTop(L, top0);
}

// --- Variable-owner table ---------------------------------------------------
// Lua cannot be handed a table of pointers (returning one from a C function
// would need the createtable/setfield half of the API, which the version DB
// does not carry), so the bindings are published the same way the namespace
// itself is: as generated Lua source. A mod reads DBH._owners as plain data and
// calls DBH.Handle/OwnerFor to turn the addresses into real handles.

std::uint32_t g_published_owner_version = 0;
std::uint32_t g_published_owner_live = 0;
std::uint64_t g_last_owner_publish_frame = 0;
constexpr std::uint64_t kOwnerPublishIntervalFrames = 600;  // ~10 s at 60 fps

void AppendLuaSingleQuoted(std::string& out, const char* s) {
  for (const char* p = s; p != nullptr && *p != '\0'; ++p) {
    const unsigned char c = static_cast<unsigned char>(*p);
    if (c < 0x20 || c >= 0x7f) continue;  // keep the emitted chunk ASCII
    if (c == '\'' || c == '\\') out.push_back('\\');
    out.push_back(static_cast<char>(c));
  }
}

bool PublishOwnerTable(void* L) {
  if (!g_bound || L == nullptr) return false;

  const std::uint32_t count = HookVarOwnerCount();
  std::string src;
  src.reserve(256 + static_cast<std::size_t>(count) * 96);
  src += "if DBH then DBH._owners = {\n";
  std::uint32_t emitted = 0;
  char buf[64];
  for (std::uint32_t i = 0; i < count; ++i) {
    std::uintptr_t svc = 0;
    std::uintptr_t owner = 0;
    const char* name = nullptr;
    const char* method = nullptr;
    std::uint32_t hits = 0;
    if (!HookVarOwnerAt(i, &svc, &name, &owner, &method, &hits)) continue;
    if (svc == 0 || name == nullptr || name[0] == '\0') continue;
    std::snprintf(buf, sizeof(buf), "['0x%llx']={['",
                  static_cast<unsigned long long>(svc));
    src += buf;
    AppendLuaSingleQuoted(src, name);
    src += "']={owner='0x";
    std::snprintf(buf, sizeof(buf), "%llx", static_cast<unsigned long long>(owner));
    src += buf;
    src += "',method='";
    AppendLuaSingleQuoted(src, (method != nullptr) ? method : "");
    src += "',hits=";
    std::snprintf(buf, sizeof(buf), "%u", hits);
    src += buf;
    src += "}},\n";
    ++emitted;
  }
  std::snprintf(buf, sizeof(buf), "} DBH._owners_version = %u end\n",
                HookVarOwnerVersion());
  src += buf;

  const int top0 = LuaGetTop(L);
  if (LoadChunk(L, src.data(), src.size(), "=dbh_owners") != 0) {
    LogWarn("lua_bridge: owner table load failed: %s", TopError(L));
    LuaSetTop(L, top0);
    return false;
  }
  if (g_pcall(L, 0, 0, 0) != 0) {
    LogWarn("lua_bridge: owner table call failed: %s", TopError(L));
    LuaSetTop(L, top0);
    return false;
  }
  LuaSetTop(L, top0);
  LogInfo("lua_bridge: variable-owner table published: %u binding(s) of %u recorded, "
          "version %u, ttl %llu frames, overflow %llu, refused %llu old / %llu dead",
          emitted, HookVarOwnerCount(), HookVarOwnerVersion(),
          static_cast<unsigned long long>(HookVarOwnerTtlFrames()),
          static_cast<unsigned long long>(HookVarOwnerOverflow()),
          static_cast<unsigned long long>(HookVarOwnerStaleCount()),
          static_cast<unsigned long long>(HookVarOwnerDeadCount()));
  return true;
}

// --- Mod loading ------------------------------------------------------------

// A mod that faults takes the game with it: pcall cannot catch an access
// violation raised inside an engine call. So each mod is stamped into
// mods\.dbh_state immediately before it runs; if the next launch finds a stamp
// that is not "ok", that mod killed the previous session, and it is skipped.
// Deleting mods\.dbh_state clears the quarantine.
const wchar_t kStateFile[] = L"\\.dbh_state";

std::string ReadStateFile(const std::wstring& path) {
  FILE* f = _wfopen(path.c_str(), L"rb");
  if (f == nullptr) return std::string();
  char buf[128] = {0};
  const std::size_t got = std::fread(buf, 1, sizeof(buf) - 1, f);
  std::fclose(f);
  return std::string(buf, got);
}

void WriteStateFile(const std::wstring& path, const char* text) {
  FILE* f = _wfopen(path.c_str(), L"wb");
  if (f == nullptr) return;
  std::fwrite(text, 1, std::strlen(text), f);
  std::fclose(f);  // flush: the stamp has to survive a hard crash
}

void LoadOneMod(void* L, const std::wstring& full, const std::string& name) {
  FILE* f = _wfopen(full.c_str(), L"rb");
  if (f == nullptr) {
    LogWarn("lua_bridge: cannot open mod '%s'", name.c_str());
    return;
  }
  std::fseek(f, 0, SEEK_END);
  const long sz = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  if (sz <= 0) {
    std::fclose(f);
    LogWarn("lua_bridge: mod '%s' is empty", name.c_str());
    return;
  }
  std::string buf(static_cast<std::size_t>(sz), '\0');
  const std::size_t got = std::fread(&buf[0], 1, static_cast<std::size_t>(sz), f);
  std::fclose(f);
  buf.resize(got);

  const int top0 = LuaGetTop(L);
  const std::string chunk = "@" + name;
  if (LoadChunk(L, buf.data(), buf.size(), chunk.c_str()) != 0) {
    LogError("lua_bridge: mod '%s' load error: %s", name.c_str(), TopError(L));
    LuaSetTop(L, top0);
    return;
  }
  if (g_pcall(L, 0, 0, 0) != 0) {
    LogError("lua_bridge: mod '%s' run error: %s", name.c_str(), TopError(L));
  } else {
    LogInfo("lua_bridge: mod '%s' loaded (%zu bytes)", name.c_str(), buf.size());
  }
  LuaSetTop(L, top0);
}

void LoadMods(void* L) {
  wchar_t path[MAX_PATH];
  const DWORD n = GetModuleFileNameW(g_self, path, MAX_PATH);
  if (n == 0 || n == MAX_PATH) {
    LogWarn("lua_bridge: could not resolve the DBHook directory; no mods loaded.");
    return;
  }
  std::wstring dir(path, n);
  const std::size_t slash = dir.find_last_of(L'\\');
  if (slash == std::wstring::npos) return;
  dir.resize(slash);
  const std::wstring mod_dir = dir + L"\\mods";
  const std::wstring pattern = mod_dir + L"\\*.lua";

  // Kill switches. 'disabled' (or DBH_NO_MODS) turns every mod off without
  // touching the folder; renaming a mod to *.lua.off disables just that one.
  const std::wstring disabled = mod_dir + L"\\disabled";
  wchar_t env[8] = {0};
  if (GetFileAttributesW(disabled.c_str()) != INVALID_FILE_ATTRIBUTES ||
      GetEnvironmentVariableW(L"DBH_NO_MODS", env, 8) > 0) {
    LogInfo("lua_bridge: mods disabled (mods\\disabled or DBH_NO_MODS); none loaded.");
    return;
  }

  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) {
    LogInfo("lua_bridge: no mods folder (%ls); none loaded.", pattern.c_str());
    return;
  }
  const std::wstring state_path = mod_dir + kStateFile;
  const std::string quarantined = ReadStateFile(state_path);
  int loaded = 0;
  int skipped = 0;
  do {
    if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
    std::wstring wname(fd.cFileName);
    std::string name(wname.begin(), wname.end());
    if (!quarantined.empty() && name == quarantined) {
      LogWarn("lua_bridge: skipping '%s': it crashed the previous session "
              "(delete mods\\.dbh_state to retry)", name.c_str());
      ++skipped;
      continue;
    }
    WriteStateFile(state_path, name.c_str());
    LoadOneMod(L, mod_dir + L"\\" + wname, name);
    ++loaded;
  } while (FindNextFileW(h, &fd) != 0);
  FindClose(h);
  WriteStateFile(state_path, "ok");
  LogInfo("lua_bridge: scanned mods folder: %d file(s), %d quarantined.", loaded, skipped);
}

}  // namespace

void LuaBridgeInit(const Runtime& rt, HMODULE self) {
  g_self = self;
  g_tolstring = reinterpret_cast<LuaTolStringFn>(rt.lua_tolstring);
  g_pushcclosure = reinterpret_cast<LuaPushCClosureFn>(rt.lua_pushcclosure);
  g_load = reinterpret_cast<LuaLoadFn>(rt.lua_load);
  g_pcall = reinterpret_cast<LuaPCallFn>(rt.lua_pcall);
  g_bound = (g_tolstring != nullptr) && (g_pushcclosure != nullptr) &&
            (g_load != nullptr) && (g_pcall != nullptr);
  if (!g_bound) {
    LogWarn("lua_bridge: Lua C API incomplete; the DBH namespace will not be injected.");
  }
}

void LuaBridgeOnCppCall(void* L) {
  if (L == nullptr || !g_bound) return;

  if (!g_bootstrapped) {
    g_bootstrapped = true;  // set first so a failure does not retry every call
    if (Bootstrap(L)) {
      g_main_state = L;
      g_lua_thread = GetCurrentThreadId();
      LogInfo("lua_bridge: DBH namespace injected (lua_State=0x%llx, thread=%lu)",
              static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(L)),
              static_cast<unsigned long>(g_lua_thread));
      LoadMods(L);
      g_last_tick_frame = HookFrameCount();
    }
    return;
  }

  // Fallback: keep ticking from the CppCall cadence until the frame dispatcher
  // proves it can tick on the Lua thread (see LuaBridgeOnFrame).
  if (g_frame_tick_active == 0) {
    const std::uint64_t frame = HookFrameCount();
    if (frame != g_last_tick_frame) {
      g_last_tick_frame = frame;
      Tick(L, frame);
    }
  }
}

void LuaBridgeOnFrame(std::uint64_t frame) {
  if (!g_bootstrapped || g_main_state == nullptr || !g_bound) return;

  if (g_lua_thread != 0 && GetCurrentThreadId() != g_lua_thread) {
    if (g_thread_warned == 0) {
      g_thread_warned = 1;
      LogWarn("lua_bridge: frame dispatcher is on thread %lu but the Lua state lives "
              "on %lu; keeping the CppCall-cadence tick.",
              static_cast<unsigned long>(GetCurrentThreadId()),
              static_cast<unsigned long>(g_lua_thread));
    }
    return;
  }

  if (g_frame_tick_active == 0) {
    g_frame_tick_active = 1;
    LogInfo("lua_bridge: frame-event source online (thread %lu).",
            static_cast<unsigned long>(GetCurrentThreadId()));
  }

  if (frame == g_last_tick_frame) return;
  g_last_tick_frame = frame;
  Tick(g_main_state, frame);

  // Republish the variable-owner bindings once the game has made some variable
  // calls, and again whenever the set changes. "Changes" includes bindings going
  // *away*: an owner the engine has stopped using ages out of the table, and the
  // published copy has to lose it too, or a mod would still be holding a handle
  // the engine-side lookup now refuses. Cheap enough to check every frame and
  // rebuild at most every ~10 s.
  if (frame >= g_last_owner_publish_frame + kOwnerPublishIntervalFrames) {
    g_last_owner_publish_frame = frame;
    const std::uint32_t v = HookVarOwnerVersion();
    const std::uint32_t live = HookVarOwnerLiveCount();
    if ((v != g_published_owner_version || live != g_published_owner_live) &&
        PublishOwnerTable(g_main_state)) {
      g_published_owner_version = v;
      g_published_owner_live = live;
    }
  }
}

bool LuaBridgeReady() { return g_bootstrapped; }

}  // namespace dbh
