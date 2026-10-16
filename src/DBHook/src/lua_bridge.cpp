#include "lua_bridge.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "guard.h"
#include "hooks.h"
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

// --- Bootstrap / tick -------------------------------------------------------

// Defines the DBH namespace in Lua. The pushed C function arrives as `...`.
const char* const kBootSrc =
    "local log = ...\n"
    "DBH = DBH or {}\n"
    "DBH.Log = log\n"
    "DBH.version = '0.5.0'\n"
    "DBH._mods = DBH._mods or {}\n"
    "function DBH.OnFrame(fn)\n"
    "  if type(fn) == 'function' then\n"
    "    DBH._mods[#DBH._mods + 1] = fn\n"
    "    return #DBH._mods\n"
    "  end\n"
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
  if (g_pcall(L, 1, 0, 0) != 0) {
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
}

bool LuaBridgeReady() { return g_bootstrapped; }

}  // namespace dbh
