#include "runtime.h"

#include "dbhsdk/aob.h"
#include "log.h"
#include "process_util.h"

namespace dbh {
namespace {

Runtime g_runtime;

constexpr std::uint32_t kMaxLuaStates = 64;  // engine caps at 49

// Resolve one anchor and log it exactly once. Keeping the report here avoids a
// second, differently-worded table in bootstrap.
std::uintptr_t Resolve(const Runtime& rt, const dbhsdk::Anchor& a, const char* what) {
  bool used_sig = false;
  const std::uintptr_t addr = dbhsdk::ResolveAnchor(rt.base, rt.image_size, a, &used_sig);
  if (addr == 0) {
    LogWarn("  %-26s : unresolved (rva=0x%X, aob=%s)", what, a.rva, a.aob ? "yes" : "no");
  } else if (used_sig) {
    LogWarn("  %-26s : 0x%llx (by signature; RVA did not validate)", what,
            static_cast<unsigned long long>(addr));
  } else {
    LogInfo("  %-26s : 0x%llx", what, static_cast<unsigned long long>(addr));
  }
  return addr;
}

std::uint32_t ReadSchedulerDword(const Runtime& rt, std::uintptr_t scheduler,
                                 std::uint32_t index) {
  std::uint32_t v = 0;
  if (rt.tv != nullptr && scheduler != 0) {
    SafeReadU32(scheduler + static_cast<std::uintptr_t>(index) * 4, v);
  }
  return v;
}

}  // namespace

void ResolveUiSubstAnchors(std::uintptr_t base, const dbhsdk::TargetVersion& tv, Runtime& rt) {
  rt = Runtime{};
  rt.base = base;
  rt.tv = &tv;
  rt.image_size = dbhsdk::ModuleImageSize(base);
  rt.ui_file_add = dbhsdk::ResolveAnchor(base, rt.image_size, tv.ui_file_add, nullptr);
  rt.engine_alloc = dbhsdk::ResolveAnchor(base, rt.image_size, tv.engine_alloc, nullptr);
  rt.engine_free = dbhsdk::ResolveAnchor(base, rt.image_size, tv.engine_free, nullptr);
  rt.engine_allocator = dbhsdk::ResolveAnchor(base, rt.image_size, tv.engine_allocator, nullptr);
}

bool ResolveRuntime(std::uintptr_t base, const dbhsdk::TargetVersion& tv, Runtime& rt,
                    std::uintptr_t hooked_ui_file_add) {
  rt = Runtime{};
  rt.base = base;
  rt.tv = &tv;
  rt.image_size = dbhsdk::ModuleImageSize(base);
  if (rt.image_size == 0) {
    LogWarn("runtime: could not read module image size; RVA verification and signature "
            "fallback are unavailable.");
  }

  rt.frame_dispatcher = Resolve(rt, tv.frame_dispatcher, "frame dispatcher");
  rt.frame_task_advance = Resolve(rt, tv.frame_task_advance, "frame task advance");
  rt.runtime_context = Resolve(rt, tv.runtime_context, "runtime context");
  rt.luna_vm_manager = Resolve(rt, tv.luna_vm_manager, "luna vm manager");
  rt.gs_vm_service = Resolve(rt, tv.gs_vm_service, "gs vm service");
  rt.gcp_script_event = Resolve(rt, tv.gcp_script_event, "gcp script-event global");
  rt.gcp_script_event_accessor =
      Resolve(rt, tv.gcp_script_event_accessor, "gcp script-event acc.");
  rt.gcp_script_event_registrar =
      Resolve(rt, tv.gcp_script_event_registrar, "gcp script-event reg.");
  rt.cpp_call_handler = Resolve(rt, tv.cpp_call_handler, "cppcall handler");
  rt.send_event = Resolve(rt, tv.send_event, "luna send-event");
  // Optional: SEQUENCE chunk handler for seq_patch. Unresolved is not an
  // error — the seq_patch hook installs only when this resolves.
  rt.seq_chunk_handler = Resolve(rt, tv.seq_chunk_handler, "seq chunk handler");
  rt.stream_read = Resolve(rt, tv.stream_read, "stream read");

  rt.lua_tolstring = Resolve(rt, tv.lua_tolstring, "lua_tolstring");
  rt.lua_pushcclosure = Resolve(rt, tv.lua_pushcclosure, "lua_pushcclosure");
  rt.lua_load = Resolve(rt, tv.lua_load, "lua_load");
  rt.lua_pcall = Resolve(rt, tv.lua_pcall, "lua_pcall");
  rt.lua_pushlstring = Resolve(rt, tv.lua_pushlstring, "lua_pushlstring");
  rt.audio_post = Resolve(rt, tv.audio_post, "audio post");
  // Optional: UI file substitution. Unresolved (e.g. retail today) only leaves
  // DBH_CAP_UI_FILES unset.
  if (hooked_ui_file_add != 0) {
    rt.ui_file_add = hooked_ui_file_add;
    LogInfo("  %-26s : 0x%llx (already hooked)", "ui file add",
            static_cast<unsigned long long>(hooked_ui_file_add));
  } else {
    rt.ui_file_add = Resolve(rt, tv.ui_file_add, "ui file add");
  }
  rt.engine_alloc = Resolve(rt, tv.engine_alloc, "engine alloc");
  rt.engine_free = Resolve(rt, tv.engine_free, "engine free");
  rt.engine_allocator = Resolve(rt, tv.engine_allocator, "engine allocator");
  // Optional: UI movie events. Unresolved only leaves DBH_CAP_UI_EVENTS unset.
  rt.ui_handler_call = Resolve(rt, tv.ui_handler_call, "ui handler call");
  rt.ui_movie_bridge_vtable = Resolve(rt, tv.ui_movie_bridge_vtable, "ui movie bridge vtable");
  // Optional: navmesh route query. Unresolved only leaves DBH.Nav unavailable.
  rt.nav_ai_core_service = Resolve(rt, tv.nav_ai_core_service, "nav ai core service");
  rt.nav_project = Resolve(rt, tv.nav_project, "nav project");
  rt.nav_path_init = Resolve(rt, tv.nav_path_init, "nav path init");
  rt.nav_path_solve = Resolve(rt, tv.nav_path_solve, "nav path solve");
  rt.nav_observer_release = Resolve(rt, tv.nav_observer_release, "nav observer release");
  // Optional: sequence clip events. Unresolved only leaves DBH_CAP_SEQUENCE_EVENTS unset.
  rt.seq_event_feed = Resolve(rt, tv.seq_event_feed, "seq event feed");

  // The hook layer needs the frame loop and the script-event primitive.
  return rt.frame_dispatcher != 0 && rt.send_event != 0;
}

std::uintptr_t ResolveScheduler(const Runtime& rt) {
  if (rt.base == 0 || rt.runtime_context == 0 || rt.tv == nullptr) return 0;
  std::uintptr_t holder = 0;
  if (!SafeReadPtr(rt.runtime_context, holder) || holder == 0) return 0;
  std::uintptr_t sched = 0;
  if (!SafeReadPtr(holder + rt.tv->runtime_scheduler_field_offset, sched)) return 0;
  return sched;
}

std::size_t ReadLuaStates(const Runtime& rt, std::uintptr_t* out, std::size_t max) {
  if (rt.base == 0 || rt.luna_vm_manager == 0 || rt.tv == nullptr || out == nullptr || max == 0) {
    return 0;
  }
  // DAT_142a14978 holds a pointer to the Luna VM manager object.
  std::uintptr_t mgr = 0;
  if (!SafeReadPtr(rt.luna_vm_manager, mgr) || mgr == 0) return 0;

  std::uint32_t count = 0;
  if (!SafeReadU32(mgr + rt.tv->luna_vm_state_count_offset, count)) return 0;
  if (count > kMaxLuaStates) count = kMaxLuaStates;

  const std::uintptr_t array = mgr + rt.tv->luna_vm_state_array_offset;
  std::size_t n = 0;
  // The engine appends new states, so the highest index is the newest. Walk
  // backwards: when count exceeds max, the newest states are the useful ones.
  for (std::uint32_t i = count; i > 0 && n < max; --i) {
    const std::uint32_t index = i - 1;
    std::uintptr_t state = 0;
    if (SafeReadPtr(array + static_cast<std::uintptr_t>(index) * sizeof(std::uintptr_t), state) &&
        state != 0) {
      out[n++] = state;
    }
  }
  return n;
}

const Runtime& GetRuntime() { return g_runtime; }
void SetRuntime(const Runtime& rt) { g_runtime = rt; }

std::uint32_t ReadFrameCounter(const Runtime& rt, std::uintptr_t scheduler) {
  const std::uint32_t index = rt.tv != nullptr ? rt.tv->scheduler_frame_counter : 0;
  return ReadSchedulerDword(rt, scheduler, index);
}

std::uint32_t ReadCurrentTask(const Runtime& rt, std::uintptr_t scheduler) {
  const std::uint32_t index = rt.tv != nullptr ? rt.tv->scheduler_current_task_index : 0;
  return ReadSchedulerDword(rt, scheduler, index);
}

}  // namespace dbh
