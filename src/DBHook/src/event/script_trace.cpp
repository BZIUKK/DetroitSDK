// lua_load observation: the opt-in script-load trace and chunk substitution.
// The detour lives here because both features share the chunk view and the
// trampoline.

#include "script_trace.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <windows.h>

#include "config.h"
#include "guard.h"
#include "hooks.h"
#include "log.h"
#include "process_util.h"

namespace dbh {
namespace {

std::atomic<std::uint64_t> g_lua_load_count{0};
std::atomic<std::uint64_t> g_lua_load_logged{0};
void* g_lua_load_trampoline = nullptr;
using LuaLoadFn = int (*)(void* L, void* reader, void* data, const char* chunkname);

// --- lua_load script-load trace ---------------------------------------------
// Answers whether the shipped BigFile scripts reach the VM through the Lua
// loader at load time (fresh) or are handed to the VM from a cache/registry.
// This is ON by default: the log it writes is the primary way a mod author finds
// the name of a shipped script to edit, so it ships enabled. Set
// DBH_TRACE_SCRIPTS=0 to turn it off. The design and how to read the output are
// in docs/qdlua-tool.md S11.
constexpr std::uint64_t kLuaLoadLogCap = 8192;

// The engine also feeds lua_load short, dynamically-built expressions
// (`SCRIPT_EXPRESSION_0x...`, hundreds per boot) that never come from BigFile,
// so by default the trace logs only named (binary) chunks and skips those, and
// the shipped-script loads are not drowned out. Setting DBH_TRACE_SCRIPT_FILTER
// to a substring logs only names containing it (case-insensitive), uncapped --
// the way to watch one script, e.g. DBH_TRACE_SCRIPT_FILTER=fGestionOptions.
//
// The engine calls lua_load the luaL_loadbuffer way: reader = getS, data =
// LoadS{ const char* s; size_t size } (see dbhsdk/version_db.cpp and the
// DbhChunkReader/LoadS pair in lua_bridge.cpp). The reader has not consumed the
// buffer on entry, so reading it here is valid; a bad pointer is trapped by the
// guard around the trace.
struct LoadSView {
  const char* s;
  std::size_t size;
};

// Opt-in: the script-load trace is a discovery tool for mod authors, not
// something a player should pay for. Enable with `trace_scripts=1`.
bool TraceEnabled() {
  // DBH_TRACE_SCRIPTS env var, else trace_scripts in DBHook.ini, else off.
  return ConfigGetBool("trace_scripts", "DBH_TRACE_SCRIPTS", false);
}

// Optional name filter for the trace (read once; empty means no filter).
const char* TraceFilter() {
  static char buf[128];
  static bool init = false;
  if (!init) {
    init = true;
    // DBH_TRACE_SCRIPT_FILTER env var, else trace_script_filter in DBHook.ini.
    ConfigGet("trace_script_filter", "DBH_TRACE_SCRIPT_FILTER", buf, sizeof(buf));
  }
  return buf;
}

char AsciiLower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool ContainsCI(const char* hay, const char* needle) {
  if (needle[0] == '\0') return true;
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

void TraceLuaLoad(void* data, const char* chunkname) {
  const LoadSView* ls = static_cast<const LoadSView*>(data);
  const char* src = ls != nullptr ? ls->s : nullptr;
  const std::size_t len = ls != nullptr ? ls->size : 0;

  char name[160];
  name[0] = '\0';
  bool binary = false;
  if (src != nullptr && len >= 16 && static_cast<unsigned char>(src[0]) == 0x1b && src[1] == 'L' &&
      src[2] == 'u' && src[3] == 'a') {
    // Standard Lua 5.1 binary chunk: 12-byte header, then a size_t-prefixed
    // source string (sizeof(size_t) == 4 for this VM). The stored length
    // includes the trailing NUL.
    binary = true;
    std::uint32_t slen = 0;
    std::memcpy(&slen, src + 12, sizeof(slen));
    if (slen > 0 && static_cast<std::size_t>(12) + 4 + slen <= len) {
      const std::size_t copy = slen < sizeof(name) - 1 ? slen : sizeof(name) - 1;
      std::memcpy(name, src + 16, copy);
      name[copy] = '\0';
    }
  } else if (chunkname != nullptr) {
    std::snprintf(name, sizeof(name), "%s", chunkname);
  }

  const char* filter = TraceFilter();
  if (filter[0] != '\0') {
    if (!ContainsCI(name, filter)) return;  // watch one script, uncapped
  } else {
    if (!binary) return;  // skip the dynamic SCRIPT_EXPRESSION_* noise
    const std::uint64_t idx = g_lua_load_logged.fetch_add(1, std::memory_order_relaxed);
    if (idx > kLuaLoadLogCap) return;
    if (idx == kLuaLoadLogCap) {
      LogInfo("scriptload: log cap (%llu) reached; further named loads counted, not logged.",
              static_cast<unsigned long long>(kLuaLoadLogCap));
      return;
    }
  }

  LogInfo("scriptload[%llu] frame=%u bytes=%zu %s \"%s\"",
          static_cast<unsigned long long>(g_lua_load_count.load(std::memory_order_relaxed)),
          HookCurrentFrame(), len, binary ? "chunk" : "text", name);
}

// The guard takes a plain `void(*)(void*)`: this carries the trace arguments.
struct TraceBody {
  void* data;
  const char* chunkname;
};

void RunTrace(void* ctx) {
  TraceBody* b = static_cast<TraceBody*>(ctx);
  TraceLuaLoad(b->data, b->chunkname);
}

// ---- script substitution (M5) -------------------------------------------
//
// DBH_SCRIPT_SUBST=<chunk-name substring>=<path to .luac>[;...]
//
// At the lua_load path a matching named chunk is handed to the engine's own
// loader as replacement bytes. It is a pointer swap inside the detour frame:
// nothing is patched on disk and the archive is never touched.
constexpr int kMaxSubstRules = 4;
constexpr std::size_t kMaxSubstBytes = 64u * 1024u * 1024u;

struct SubstRule {
  char match[96];
  char path[480];
  char* data;
  std::size_t size;
  bool loaded;
  bool ok;
};

SubstRule g_subst[kMaxSubstRules];
int g_subst_count = 0;
bool g_subst_parsed = false;
std::mutex g_subst_mutex;

void ParseSubstRules() {
  if (g_subst_parsed) return;
  g_subst_parsed = true;
  char spec[2048];
  // DBH_SCRIPT_SUBST env var, else script_subst in DBHook.ini.
  if (!ConfigGet("script_subst", "DBH_SCRIPT_SUBST", spec, sizeof(spec))) return;
  char* p = spec;
  while (*p != '\0' && g_subst_count < kMaxSubstRules) {
    char* end = p;
    while (*end != '\0' && *end != ';') ++end;
    const char sep = *end;
    *end = '\0';
    char* eq = p;
    while (*eq != '\0' && *eq != '=') ++eq;
    if (*eq == '=') {
      *eq = '\0';
      const char* pattern = p;
      const char* path = eq + 1;
      if (pattern[0] != '\0' && path[0] != '\0') {
        SubstRule& r = g_subst[g_subst_count];
        std::snprintf(r.match, sizeof(r.match), "%s", pattern);
        std::snprintf(r.path, sizeof(r.path), "%s", path);
        r.data = nullptr;
        r.size = 0;
        r.loaded = false;
        r.ok = false;
        ++g_subst_count;
      }
    }
    *end = sep;
    if (sep == '\0') break;
    p = end + 1;
  }
  if (g_subst_count > 0) {
    LogInfo("subst: %d rule(s) configured (script_subst).", g_subst_count);
  }
}

bool SubstEnabled() {
  std::lock_guard<std::mutex> lock(g_subst_mutex);
  ParseSubstRules();
  return g_subst_count > 0;
}

bool LoadSubstRule(SubstRule& r) {
  if (r.loaded) return r.ok;
  r.loaded = true;
  HANDLE h = CreateFileA(r.path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    LogWarn("subst: cannot open \"%s\" (error %lu).", r.path, GetLastError());
    return false;
  }
  LARGE_INTEGER sz;
  if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 ||
      static_cast<unsigned long long>(sz.QuadPart) > kMaxSubstBytes) {
    LogWarn("subst: \"%s\" has an unsupported size.", r.path);
    CloseHandle(h);
    return false;
  }
  const std::size_t size = static_cast<std::size_t>(sz.QuadPart);
  char* buf = static_cast<char*>(std::malloc(size));
  if (buf == nullptr) {
    LogWarn("subst: out of memory for \"%s\".", r.path);
    CloseHandle(h);
    return false;
  }
  DWORD got = 0;
  const BOOL read = ReadFile(h, buf, static_cast<DWORD>(size), &got, nullptr);
  CloseHandle(h);
  if (!read || got != size) {
    LogWarn("subst: short read on \"%s\".", r.path);
    std::free(buf);
    return false;
  }
  if (size < 16 || static_cast<unsigned char>(buf[0]) != 0x1b || buf[1] != 'L' || buf[2] != 'u' ||
      buf[3] != 'a') {
    LogWarn("subst: \"%s\" is not a Lua binary chunk.", r.path);
    std::free(buf);
    return false;
  }
  r.data = buf;
  r.size = size;
  r.ok = true;
  LogInfo("subst: loaded \"%s\" (%zu bytes) for pattern \"%s\".", r.path, size, r.match);
  return true;
}

// Name of the chunk being loaded, from the binary header or the loader's name.
void DescribeChunk(const char* src, std::size_t len, const char* chunkname, char* name,
                   std::size_t cap, bool* binary) {
  name[0] = '\0';
  *binary = false;
  if (src != nullptr && len >= 16 && static_cast<unsigned char>(src[0]) == 0x1b && src[1] == 'L' &&
      src[2] == 'u' && src[3] == 'a') {
    *binary = true;
    std::uint32_t slen = 0;
    std::memcpy(&slen, src + 12, sizeof(slen));
    if (slen > 0 && static_cast<std::size_t>(12) + 4 + slen <= len) {
      const std::size_t copy = slen < cap - 1 ? slen : cap - 1;
      std::memcpy(name, src + 16, copy);
      name[copy] = '\0';
    }
  } else if (chunkname != nullptr) {
    std::snprintf(name, cap, "%s", chunkname);
  }
}

SubstRule* MatchSubstRule(const char* name) {
  std::lock_guard<std::mutex> lock(g_subst_mutex);
  ParseSubstRules();
  for (int i = 0; i < g_subst_count; ++i) {
    if (ContainsCI(name, g_subst[i].match) && LoadSubstRule(g_subst[i])) return &g_subst[i];
  }
  return nullptr;
}

}

extern "C" int DetourLuaLoad(void* L, void* reader, void* data, const char* chunkname) {
  g_lua_load_count.fetch_add(1, std::memory_order_relaxed);
  TraceBody tb{data, chunkname};
  GuardRun(&RunTrace, &tb);
  auto fn = reinterpret_cast<LuaLoadFn>(g_lua_load_trampoline);

  // M5: optional substitution at the load path (DBH_SCRIPT_SUBST).
  const LoadSView* ls = static_cast<const LoadSView*>(data);
  if (ls != nullptr && ls->s != nullptr && ls->size >= 16 && ls->size <= kMaxSubstBytes) {
    char name[160];
    bool binary = false;
    DescribeChunk(ls->s, ls->size, chunkname, name, sizeof(name), &binary);
    if (name[0] != '\0') {
      SubstRule* rule = MatchSubstRule(name);
      if (rule != nullptr) {
        LoadSView repl{rule->data, rule->size};
        LogInfo("subst: \"%s\" bytes=%zu -> %zu (%s)", name, ls->size, rule->size, rule->path);
        return fn(L, reader, &repl, chunkname);
      }
    }
  }
  return fn(L, reader, data, chunkname);
}


bool TraceScriptsEnabled() { return TraceEnabled(); }
bool SubstConfigured() { return SubstEnabled(); }

void* ScriptTraceDetour() {
  return reinterpret_cast<void*>(&DetourLuaLoad);
}

void** ScriptTraceTrampolineSlot() { return &g_lua_load_trampoline; }

std::uint64_t ScriptTraceLoadCount() {
  return g_lua_load_count.load(std::memory_order_relaxed);
}

}  // namespace dbh
