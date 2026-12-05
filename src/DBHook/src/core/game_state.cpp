#include "game_state.h"

#include <cstdio>
#include <cstring>
#include <mutex>

#include "cppcall_diag.h"
#include "log.h"
#include "lua_abi.h"
#include "process_util.h"

namespace dbh {
namespace {

constexpr std::size_t kTextCap = 96;
constexpr std::size_t kEventCap = 128;

struct State {
  char chapter[kTextCap];
  char checkpoint[kTextCap];
  char scene[kTextCap];
  char last_event[32];
  bool scene_active;
  bool scan;
  bool paused;
  bool controller_available;
  int controller_type = -1;
  int subscene = -1;  // no subscene until SubSceneStart; matches SubSceneEnd/reset
  std::uint64_t frame;
  std::uint32_t generation;
};

struct Event {
  char type[32];
  char arg[kTextCap];
  char arg2[32];
  std::uint64_t frame;
};

State g_state{};
Event g_events[kEventCap]{};
std::size_t g_head = 0;   // next event to read
std::size_t g_tail = 0;   // next slot to write
std::size_t g_count = 0;
std::mutex g_mu;

void CopyText(char* dst, const char* src) {
  if (src == nullptr) src = "";
  std::size_t i = 0;
  for (; i + 1 < kTextCap && src[i] != '\0'; ++i) dst[i] = src[i];
  dst[i] = '\0';
}

void CopyText(char* dst, const char* src, std::size_t len) {
  if (src == nullptr || len == 0) {
    dst[0] = '\0';
    return;
  }
  if (len >= kTextCap) len = kTextCap - 1;
  std::memcpy(dst, src, len);
  dst[len] = '\0';
}

bool StartsWith(const char* s, const char* prefix) {
  const std::size_t n = std::strlen(prefix);
  return std::strncmp(s, prefix, n) == 0;
}

bool ReadNumber(std::uintptr_t tv, float& out) {
  std::uint32_t tt = 0;
  if (!SafeReadU32(tv + lua::kTValueTypeOffset, tt) || tt != lua::kTNumber) return false;
  std::uint32_t bits = 0;
  if (!SafeReadU32(tv, bits)) return false;
  std::memcpy(&out, &bits, sizeof(float));
  return true;
}

void EmitLocked(const char* type, std::uint64_t frame, const char* arg, const char* arg2) {
  Event& e = g_events[g_tail];
  CopyText(e.type, type);
  CopyText(e.arg, arg);
  CopyText(e.arg2, arg2);
  e.frame = frame;
  g_tail = (g_tail + 1) % kEventCap;
  if (g_count == kEventCap) {
    g_head = (g_head + 1) % kEventCap;
  } else {
    ++g_count;
  }
  CopyText(g_state.last_event, type);
  g_state.frame = frame;
  ++g_state.generation;
}

// The storyboard publishes the live scene label with
//   SetVariableString(e0ceec34-…, "<chapter label>", <holder>)
// Observing that write gives DBH.Game a live scene name for free: no polling,
// no CppCall from Lua. The save path below stays the source for checkpoint
// identity because the storyboard never writes it.
//
// Provenance: this GUID is game data from the BigFile GAME_OBJECT_GROUP symbol
// bank (symbol "GM strSceneName", id 4fd306b86de1be9c), written by the shipped
// Detroit_Storyboard script. It is NOT an executable anchor and not a mod
// probe: REA found no copy in DetroitBecomeHuman.exe, and no tracked mod writes
// it. It is intentionally kept here as target-build data rather than resolved
// through the SHA-256 anchor table. Only the variable name is matched; the
// holder object is not checked.
constexpr char kSceneVarGuid[] = "e0ceec34-3cc2-4ae8-b5b2-bd7477dc9fed";
constexpr std::uint32_t kSceneVarLen = sizeof(kSceneVarGuid) - 1;

bool NoteSceneLocked(const char* value, std::uint64_t frame) {
  if (value == nullptr || value[0] == '\0') return false;
  if (std::strcmp(g_state.scene, value) == 0) return false;
  CopyText(g_state.scene, value);
  EmitLocked("scene", frame, g_state.scene, "");
  return true;
}

constexpr char kControllerVar[] = "iControllerType";
constexpr std::uint32_t kControllerVarLen = sizeof(kControllerVar) - 1;

void NoteControllerLocked(int value, std::uint64_t frame) {
  if (g_state.controller_available && g_state.controller_type == value) return;
  g_state.controller_available = true;
  g_state.controller_type = value;
  char buf[16] = {0};
  std::snprintf(buf, sizeof(buf), "%d", value);
  EmitLocked("controller", frame, buf, "");
}

// The save system writes its full path through SetVariableString. That path is
// the only chapter/checkpoint identity CppCall exposes, and it is already a
// plain string in the save file, so no game-derived GUID is needed for it.
void SetPathLocked(const char* value, std::uint64_t frame) {
  static const char kCheckpointPrefix[] = "Game/Checkpoints/";
  static const char kChapterPrefix[] = "Game/Chapters/";

  char chapter[kTextCap] = {0};
  char checkpoint[kTextCap] = {0};
  bool have_checkpoint = false;

  if (StartsWith(value, kCheckpointPrefix)) {
    const char* rest = value + sizeof(kCheckpointPrefix) - 1;
    // The non-persistent autosave has no chapter segment; ignore it rather than
    // reporting "Checkpoint" as a chapter.
    if (std::strcmp(rest, "Checkpoint") == 0) return;
    const char* slash = std::strchr(rest, '/');
    if (slash == nullptr || slash == rest || slash[1] == '\0') return;
    CopyText(chapter, rest, static_cast<std::size_t>(slash - rest));
    CopyText(checkpoint, slash + 1);
    have_checkpoint = true;
  } else if (StartsWith(value, kChapterPrefix)) {
    const char* rest = value + sizeof(kChapterPrefix) - 1;
    if (rest[0] == '\0') return;
    CopyText(chapter, rest);
  } else {
    return;
  }

  const bool chapter_changed = std::strcmp(g_state.chapter, chapter) != 0;
  if (chapter_changed) {
    CopyText(g_state.chapter, chapter);
    if (!have_checkpoint) g_state.checkpoint[0] = '\0';
    EmitLocked("chapter", frame, g_state.chapter, "");
  }
  if (have_checkpoint && std::strcmp(g_state.checkpoint, checkpoint) != 0) {
    CopyText(g_state.checkpoint, checkpoint);
    EmitLocked("checkpoint", frame, g_state.checkpoint, "");
  }
}

void OnMethodLocked(const char* method, std::uintptr_t base, int nargs,
                    std::uint64_t frame) {
  if (std::strcmp(method, "SceneStart") == 0) {
    if (!g_state.scene_active) {
      g_state.scene_active = true;
      EmitLocked("scene_start", frame, "", "");
    }
    return;
  }
  if (std::strcmp(method, "SceneEnd") == 0) {
    if (g_state.scene_active) {
      g_state.scene_active = false;
      EmitLocked("scene_end", frame, "", "");
    }
    return;
  }
  if (std::strcmp(method, "SubSceneStart") == 0) {
    int index = 0;
    char buf[16] = {0};
    float n = 0.0f;
    if (nargs >= 3 && ReadNumber(base + 2 * lua::kTValueSize, n)) {
      index = static_cast<int>(n);
      std::snprintf(buf, sizeof(buf), "%d", index);
    }
    g_state.subscene = index;
    EmitLocked("subscene_start", frame, buf, "");
    return;
  }
  if (std::strcmp(method, "SubSceneEnd") == 0) {
    g_state.subscene = -1;
    EmitLocked("subscene_end", frame, "", "");
    return;
  }
  if (std::strcmp(method, "PauseStart") == 0) {
    if (!g_state.paused) {
      g_state.paused = true;
      EmitLocked("pause_start", frame, "", "");
    }
    return;
  }
  if (std::strcmp(method, "PauseEnd") == 0) {
    if (g_state.paused) {
      g_state.paused = false;
      EmitLocked("pause_end", frame, "", "");
    }
    return;
  }
  if (std::strcmp(method, "MindPalaceStart") == 0) {
    if (!g_state.scan) {
      g_state.scan = true;
      EmitLocked("scan_start", frame, "", "");
    }
    return;
  }
  if (std::strcmp(method, "MindPalaceEnd") == 0) {
    if (g_state.scan) {
      g_state.scan = false;
      EmitLocked("scan_end", frame, "", "");
    }
    return;
  }
  if (std::strcmp(method, "Analyze") == 0 || std::strcmp(method, "Reconstruct") == 0) {
    char target[kTextCap] = {0};
    char status[32] = {0};
    if (nargs >= 3) {
      ReadStringValue(base + 2 * lua::kTValueSize, target, sizeof(target) - 1);
    }
    if (nargs >= 4) {
      ReadStringValue(base + 3 * lua::kTValueSize, status, sizeof(status) - 1);
    }
    EmitLocked(method[0] == 'A' ? "analyze" : "reconstruct", frame, target, status);
  }
}

}  // namespace

void GameStateObserve(void* L, int nargs, std::uint64_t frame) {
  if (L == nullptr || nargs < 2) return;
  const auto state = reinterpret_cast<std::uintptr_t>(L);
  std::uintptr_t base = 0;
  if (!SafeReadPtr(state + lua::kBaseOffset, base) || base == 0) return;

  // Fast reject: the method slot is a Lua TString, and only the lengths of the
  // lifecycle / save-path methods can possibly match. The TValue holds a pointer
  // to the TString; the length lives in the TString header, not inline in the
  // TValue. Reading it is two cached reads; ReadStringValue + the strcmp chain
  // costs a string copy and up to 12 comparisons on every CppCall.
  std::uint32_t method_type = 0;
  if (!SafeReadU32(base + lua::kTValueSize + lua::kTValueTypeOffset, method_type) ||
      method_type != lua::kTString) {
    return;
  }
  std::uintptr_t method_ts = 0;
  if (!SafeReadPtr(base + lua::kTValueSize, method_ts) || method_ts == 0) return;
  std::uint32_t method_len = 0;
  if (!SafeReadU32(method_ts + lua::kTStringLenOffset, method_len)) return;
  switch (method_len) {
    case 7:   // Analyze
    case 8:   // SceneEnd, PauseEnd
    case 10:  // SceneStart, PauseStart
    case 11:  // SubSceneEnd, Reconstruct
    case 13:  // SubSceneStart, MindPalaceEnd
    case 14:  // SetVariableInt, AddVariableInt
    case 15:  // MindPalaceStart, iControllerType
    case 17:  // SetVariableString, AddVariableString
      break;
    default:
      return;
  }

  char method[32] = {0};
  if (!ReadStringValue(base + lua::kTValueSize, method, sizeof(method) - 1)) return;
  if (method[0] == '\0') return;

  const bool is_set = std::strcmp(method, "SetVariableString") == 0 ||
                      std::strcmp(method, "AddVariableString") == 0;
  const bool is_int = std::strcmp(method, "SetVariableInt") == 0 ||
                      std::strcmp(method, "AddVariableInt") == 0;
  const bool is_life = std::strcmp(method, "SceneStart") == 0 ||
                       std::strcmp(method, "SceneEnd") == 0 ||
                       std::strcmp(method, "SubSceneStart") == 0 ||
                       std::strcmp(method, "SubSceneEnd") == 0 ||
                       std::strcmp(method, "PauseStart") == 0 ||
                       std::strcmp(method, "PauseEnd") == 0 ||
                       std::strcmp(method, "MindPalaceStart") == 0 ||
                       std::strcmp(method, "MindPalaceEnd") == 0 ||
                       std::strcmp(method, "Analyze") == 0 ||
                       std::strcmp(method, "Reconstruct") == 0;
  if (!is_set && !is_int && !is_life) return;

  std::lock_guard<std::mutex> lock(g_mu);
  if (is_int) {
    if (nargs < 4) return;
    std::uintptr_t name_ts = 0;
    std::uint32_t name_type = 0;
    std::uint32_t name_len = 0;
    if (!SafeReadU32(base + 2 * lua::kTValueSize + lua::kTValueTypeOffset, name_type) ||
        name_type != lua::kTString ||
        !SafeReadPtr(base + 2 * lua::kTValueSize, name_ts) || name_ts == 0 ||
        !SafeReadU32(name_ts + lua::kTStringLenOffset, name_len) ||
        name_len != kControllerVarLen) {
      return;
    }
    char name[32] = {0};
    if (!ReadStringValue(base + 2 * lua::kTValueSize, name, sizeof(name) - 1) ||
        std::strcmp(name, kControllerVar) != 0) {
      return;
    }
    float value = 0.0f;
    if (!ReadNumber(base + 3 * lua::kTValueSize, value)) return;
    NoteControllerLocked(static_cast<int>(value), frame);
    return;
  }
  if (is_set) {
    if (nargs < 4) return;
    // The live scene label is the only name this hook looks for. Check the
    // name's TString length first: a full ReadStringValue costs a readability
    // probe and a byte-by-byte copy, while every other Set/AddVariableString
    // (save paths and unrelated variables) fails this 36-byte test.
    std::uintptr_t name_ts = 0;
    std::uint32_t name_len = 0;
    std::uint32_t name_type = 0;
    if (SafeReadU32(base + 2 * lua::kTValueSize + lua::kTValueTypeOffset, name_type) &&
        name_type == lua::kTString &&
        SafeReadPtr(base + 2 * lua::kTValueSize, name_ts) && name_ts != 0 &&
        SafeReadU32(name_ts + lua::kTStringLenOffset, name_len) &&
        name_len == kSceneVarLen) {
      char name[64] = {0};
      if (ReadStringValue(base + 2 * lua::kTValueSize, name, sizeof(name) - 1) &&
          std::strcmp(name, kSceneVarGuid) == 0) {
        char value[128] = {0};
        if (!ReadStringValue(base + 3 * lua::kTValueSize, value, sizeof(value) - 1)) return;
        if (NoteSceneLocked(value, frame)) {
          LogInfo("gamestate: live scene '%s'", g_state.scene);
        }
        return;
      }
    }
    char value[128] = {0};
    if (!ReadStringValue(base + 3 * lua::kTValueSize, value, sizeof(value) - 1)) return;
    if (!StartsWith(value, "Game/Checkpoints/") && !StartsWith(value, "Game/Chapters/")) return;
    SetPathLocked(value, frame);
    return;
  }
  OnMethodLocked(method, base, nargs, frame);
}

bool GameStateNoteVariableSet(const char* name, const char* value,
                              std::uint64_t frame) {
  if (name == nullptr || value == nullptr) return false;
  if (std::strcmp(name, kSceneVarGuid) != 0) return false;
  std::lock_guard<std::mutex> lock(g_mu);
  return NoteSceneLocked(value, frame);
}

bool GameStateCopyFlow(FlowSnapshot* out) {
  if (out == nullptr) return false;
  std::lock_guard<std::mutex> lock(g_mu);
  std::memcpy(out->chapter, g_state.chapter, sizeof(out->chapter));
  std::memcpy(out->checkpoint, g_state.checkpoint, sizeof(out->checkpoint));
  std::memcpy(out->scene, g_state.scene, sizeof(out->scene));
  std::memcpy(out->last_event, g_state.last_event, sizeof(out->last_event));
  out->scene_active = g_state.scene_active;
  out->scan = g_state.scan;
  out->paused = g_state.paused;
  out->subscene = g_state.subscene;
  out->frame = g_state.frame;
  out->generation = g_state.generation;
  return true;
}

bool GameStateControllerType(std::int32_t* out) {
  if (out == nullptr) return false;
  std::lock_guard<std::mutex> lock(g_mu);
  if (!g_state.controller_available) return false;
  *out = g_state.controller_type;
  return true;
}

std::size_t GameStateSnapshot(char* out, std::size_t cap) {
  if (out == nullptr || cap == 0) return 0;
  std::lock_guard<std::mutex> lock(g_mu);
  const int n = std::snprintf(
      out, cap,
      "chapter=%s\ncheckpoint=%s\nscene=%s\nscene_active=%d\nscan=%d\npaused=%d\n"
      "subscene=%d\nframe=%llu\ngeneration=%u\nlast_event=%s\n",
      g_state.chapter, g_state.checkpoint, g_state.scene,
      g_state.scene_active ? 1 : 0,
      g_state.scan ? 1 : 0, g_state.paused ? 1 : 0, g_state.subscene,
      static_cast<unsigned long long>(g_state.frame), g_state.generation,
      g_state.last_event);
  if (n < 0 || static_cast<std::size_t>(n) >= cap) {
    out[0] = '\0';
    return 0;
  }
  return static_cast<std::size_t>(n);
}

std::size_t GameStateDrain(char* out, std::size_t cap, std::size_t max_events) {
  if (out == nullptr || cap == 0 || max_events == 0) return 0;
  std::lock_guard<std::mutex> lock(g_mu);
  std::size_t used = 0;
  std::size_t emitted = 0;
  while (g_count != 0 && emitted < max_events) {
    const Event& e = g_events[g_head];
    const int n = std::snprintf(out + used, cap - used, "%s\t%llu\t%s\t%s\n", e.type,
                                static_cast<unsigned long long>(e.frame), e.arg, e.arg2);
    if (n < 0 || static_cast<std::size_t>(n) >= cap - used) break;
    used += static_cast<std::size_t>(n);
    g_head = (g_head + 1) % kEventCap;
    --g_count;
    ++emitted;
  }
  return used;
}

void GameStateReset() {
  std::lock_guard<std::mutex> lock(g_mu);
  g_state = State{};
  g_state.subscene = -1;
  g_head = 0;
  g_tail = 0;
  g_count = 0;
}

}  // namespace dbh
