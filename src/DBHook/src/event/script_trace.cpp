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
// OFF by default: enable with `trace_scripts=1` (or DBH_TRACE_SCRIPTS=1). The
// design and how to read the output are in docs/qdlua-tool.md S11.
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
// buffer on entry, so reading it here is valid. Both readers of `data` (the
// trace and the substitution probe) run under GuardRun, and the substitution
// probe is skipped entirely while no rule is active.
struct LoadSView {
  const char* s;
  std::size_t size;
};

// Opt-in: the script-load trace is a discovery tool for mod authors, not
// something a player should pay for. Enable with `trace_scripts=1` (off by
// default since build 0.13.0; see docs/status.md).
bool TraceEnabled() {
  // DBH_TRACE_SCRIPTS env var, else trace_scripts in DBHook.ini, else off.
  // Read once: this is consulted on every lua_load, and ConfigGet() does an
  // environment lookup, a string lowercase and a map find per call.
  static const bool enabled = ConfigGetBool("trace_scripts", "DBH_TRACE_SCRIPTS", false);
  return enabled;
}

// Optional name filter for the trace (read once; empty means no filter).
const char* TraceFilter() {
  // Function-local static: thread-safe initialization (the old manual flag was
  // not, and the trace can be reached from more than one lua_State).
  static const std::string filter = [] {
    char buf[128] = {0};
    // DBH_TRACE_SCRIPT_FILTER env var, else trace_script_filter in DBHook.ini.
    ConfigGet("trace_script_filter", "DBH_TRACE_SCRIPT_FILTER", buf, sizeof(buf));
    return std::string(buf);
  }();
  return filter.c_str();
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
  // Installed for subst even when trace_scripts=0; the trace body must honor
  // the switch itself or the subst install re-enables the log flood silently.
  if (!TraceEnabled()) return;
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
constexpr int kMaxSubstRules = 16;
constexpr std::size_t kMaxSubstBytes = 64u * 1024u * 1024u;

struct SubstRule {
  char match[96];
  char path[480];
  char owner[64];
  char* data;
  std::size_t size;
  bool loaded;
  bool ok;
  bool active;
};

SubstRule g_subst[kMaxSubstRules];
int g_subst_count = 0;  // highest initialised slot + 1 (slots may be inactive)
bool g_subst_parsed = false;
std::mutex g_subst_mutex;

// Hot-path copy of "at least one rule is active". DetourLuaLoad reads this
// before touching the reader's data: with no rules (the default) it must not
// interpret `data` at all, so a build whose loader passes something other than
// LoadS cannot fault here. Updated under g_subst_mutex on every mutation.
std::atomic<bool> g_subst_active{false};

void RefreshSubstActiveLocked() {
  bool any = false;
  for (int i = 0; i < g_subst_count; ++i) {
    if (g_subst[i].active) {
      any = true;
      break;
    }
  }
  g_subst_active.store(any, std::memory_order_relaxed);
}

void ParseSubstRules() {
  if (g_subst_parsed) return;
  g_subst_parsed = true;
  char spec[8192];
  // DBH_SCRIPT_SUBST env var, else script_subst in DBHook.ini.
  if (!ConfigGet("script_subst", "DBH_SCRIPT_SUBST", spec, sizeof(spec))) return;
  if (std::strlen(spec) >= sizeof(spec) - 1) {
    LogWarn("subst: script_subst value fills the buffer; trailing rules were dropped.");
  }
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
        std::snprintf(r.owner, sizeof(r.owner), "%s", "ini");
        if (std::strlen(pattern) >= sizeof(r.match) ||
            std::strlen(path) >= sizeof(r.path)) {
          LogWarn("subst: rule pattern/path too long; truncated to fit.");
        }
        r.data = nullptr;
        r.size = 0;
        r.loaded = false;
        r.ok = false;
        r.active = true;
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
  RefreshSubstActiveLocked();
}

bool SubstEnabled() {
  std::lock_guard<std::mutex> lock(g_subst_mutex);
  ParseSubstRules();
  for (int i = 0; i < g_subst_count; ++i) {
    if (g_subst[i].active) return true;
  }
  return false;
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

// Finds the first active rule matching `name`, ensures its bytes are loaded, and
// copies them into `out` while the mutex is held. Handing out a copy (rather
// than the slot pointer) means a concurrent mod unload/reload cannot free the
// buffer while lua_load is reading it: release and slot reuse both happen under
// the same mutex. Returns false if no rule matches.
bool MatchSubstRuleCopy(const char* name, std::vector<char>& out, char* path_out,
                        std::size_t path_cap) {
  std::lock_guard<std::mutex> lock(g_subst_mutex);
  ParseSubstRules();
  for (int i = 0; i < g_subst_count; ++i) {
    if (!g_subst[i].active) continue;
    if (!ContainsCI(name, g_subst[i].match) || !LoadSubstRule(g_subst[i])) continue;
    if (g_subst[i].data == nullptr || g_subst[i].size == 0) continue;
    out.assign(g_subst[i].data, g_subst[i].data + g_subst[i].size);
    if (path_out != nullptr && path_cap != 0) {
      std::snprintf(path_out, path_cap, "%s", g_subst[i].path);
    }
    return true;
  }
  return false;
}

// Reads the chunk name for the subst check. Guarded: this is the only place
// that interprets the reader's `data` pointer, and it runs on every load while
// a rule is active.
struct SubstProbe {
  const void* data;
  const char* chunkname;
  char name[160];
  std::size_t size;
  bool have_name;
};

void RunSubstProbe(void* ctx) {
  SubstProbe* p = static_cast<SubstProbe*>(ctx);
  const LoadSView* ls = static_cast<const LoadSView*>(p->data);
  if (ls == nullptr || ls->s == nullptr || ls->size < 16 || ls->size > kMaxSubstBytes) return;
  bool binary = false;
  DescribeChunk(ls->s, ls->size, p->chunkname, p->name, sizeof(p->name), &binary);
  p->size = ls->size;
  p->have_name = p->name[0] != '\0';
}

// Registers a mod-owned replacement. Called on the Lua thread; the slot is
// reused after the owning mod unloads, so a reload cycle does not exhaust the
// table. The path is already absolute (resolved under <game>\mods).
bool ScriptsAddReplaceImpl(const char* owner, const char* match, const char* path) {
  if (owner == nullptr || match == nullptr || path == nullptr) return false;
  if (match[0] == '\0' || path[0] == '\0') return false;
  std::lock_guard<std::mutex> lock(g_subst_mutex);
  ParseSubstRules();
  int slot = -1;
  for (int i = 0; i < g_subst_count; ++i) {
    if (!g_subst[i].active) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    if (g_subst_count >= kMaxSubstRules) {
      LogWarn("subst: cannot register a rule for '%s'; the table is full (%d).", owner,
              kMaxSubstRules);
      return false;
    }
    slot = g_subst_count++;
  }
  SubstRule& r = g_subst[slot];
  std::free(r.data);
  r.data = nullptr;
  r.size = 0;
  std::snprintf(r.match, sizeof(r.match), "%s", match);
  std::snprintf(r.path, sizeof(r.path), "%s", path);
  std::snprintf(r.owner, sizeof(r.owner), "%s", owner);
  r.loaded = false;
  r.ok = false;
  r.active = true;
  RefreshSubstActiveLocked();
  LogInfo("subst: \"%s\" registered by '%s' (path \"%s\").", match, owner, path);
  return true;
}

void ScriptsReleaseOwnerImpl(const char* owner) {
  if (owner == nullptr || owner[0] == '\0') return;
  // `script_subst` rules are process-lifetime configuration, never a mod's to
  // drop; only a mod literally named "ini" could otherwise reach them.
  if (std::strcmp(owner, "ini") == 0) return;
  std::lock_guard<std::mutex> lock(g_subst_mutex);
  ParseSubstRules();
  int removed = 0;
  for (int i = 0; i < g_subst_count; ++i) {
    SubstRule& r = g_subst[i];
    if (!r.active || std::strncmp(r.owner, owner, sizeof(r.owner)) != 0) continue;
    std::free(r.data);
    r.data = nullptr;
    r.size = 0;
    r.loaded = false;
    r.ok = false;
    r.active = false;
    ++removed;
  }
  if (removed > 0) {
    RefreshSubstActiveLocked();
    LogInfo("subst: released %d rule(s) owned by '%s'.", removed, owner);
  }
}

}  // namespace

bool ScriptsAddReplace(const char* owner, const char* match, const char* path) {
  return ScriptsAddReplaceImpl(owner, match, path);
}

void ScriptsReleaseOwner(const char* owner) { ScriptsReleaseOwnerImpl(owner); }

extern "C" int DetourLuaLoad(void* L, void* reader, void* data, const char* chunkname) {
  g_lua_load_count.fetch_add(1, std::memory_order_relaxed);
  if (TraceEnabled()) {
    TraceBody tb{data, chunkname};
    GuardRun(&RunTrace, &tb);
  }
  auto fn = reinterpret_cast<LuaLoadFn>(g_lua_load_trampoline);

  // M5: optional substitution at the load path (DBH_SCRIPT_SUBST). With no
  // active rule this must not touch `data` at all: the reader layout is only
  // known for the shipped builds, and the detour is installed for every
  // mods-on session. The probe is guarded for the same reason.
  if (g_subst_active.load(std::memory_order_relaxed)) {
    SubstProbe probe{};
    probe.data = data;
    probe.chunkname = chunkname;
    GuardRun(&RunSubstProbe, &probe);
    if (probe.have_name) {
      std::vector<char> repl_bytes;
      char repl_path[480] = {0};
      if (MatchSubstRuleCopy(probe.name, repl_bytes, repl_path, sizeof(repl_path))) {
        LoadSView repl{repl_bytes.data(), repl_bytes.size()};
        LogInfo("subst: \"%s\" bytes=%zu -> %zu (%s)", probe.name, probe.size, repl.size,
                repl_path);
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
