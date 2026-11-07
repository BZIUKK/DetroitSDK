#include "runtime.h"

#include "dbhsdk/aob.h"
#include "log.h"
#include "process_util.h"

namespace dbh {
namespace {

Runtime g_runtime;

std::uintptr_t Resolve(const Runtime& rt, const dbhsdk::Anchor& a, bool* by_sig,
                       const char* what) {
  bool used_sig = false;
  const std::uintptr_t addr = dbhsdk::ResolveAnchor(rt.base, rt.image_size, a, &used_sig);
  if (by_sig != nullptr) *by_sig = used_sig;
  if (addr == 0) {
    LogWarn("runtime: anchor '%s' unresolved (rva=0x%X, aob=%s)", what, a.rva,
            a.aob ? "yes" : "no");
  } else if (used_sig) {
    LogWarn("runtime: anchor '%s' resolved by SIGNATURE at 0x%llx (rva 0x%X did not "
            "validate)", what, static_cast<unsigned long long>(addr), a.rva);
  }
  return addr;
}

}  // namespace

bool ResolveRuntime(std::uintptr_t base, const dbhsdk::TargetVersion& tv, Runtime& rt) {
  rt = Runtime{};
  rt.base = base;
  rt.tv = &tv;
  rt.image_size = dbhsdk::ModuleImageSize(base);
  if (rt.image_size == 0) {
    LogWarn("runtime: could not read module image size; signature fallback disabled.");
  }

  rt.frame_dispatcher = Resolve(rt, tv.frame_dispatcher, &rt.frame_dispatcher_by_sig,
                                "frame_dispatcher");
  rt.frame_task_advance =
      Resolve(rt, tv.frame_task_advance, &rt.frame_task_advance_by_sig, "frame_task_advance");
  rt.runtime_context = Resolve(rt, tv.runtime_context, nullptr, "runtime_context");
  rt.luna_vm_manager = Resolve(rt, tv.luna_vm_manager, nullptr, "luna_vm_manager");
  rt.gs_vm_service = Resolve(rt, tv.gs_vm_service, nullptr, "gs_vm_service");
  rt.gcp_script_event = Resolve(rt, tv.gcp_script_event, nullptr, "gcp_script_event");
  rt.gcp_script_event_accessor =
      Resolve(rt, tv.gcp_script_event_accessor, nullptr, "gcp_script_event_accessor");
  rt.gcp_script_event_registrar =
      Resolve(rt, tv.gcp_script_event_registrar, &rt.registrar_by_sig, "gcp_script_event_registrar");
  rt.cpp_call_handler =
      Resolve(rt, tv.cpp_call_handler, &rt.cpp_call_by_sig, "cpp_call_handler");
  rt.send_event = Resolve(rt, tv.send_event, &rt.send_event_by_sig, "send_event");
  // Optional: SEQUENCE chunk handler for seq_patch. Unresolved is not an
  // error — the seq_patch hook installs only when this resolves.
  rt.seq_chunk_handler = Resolve(rt, tv.seq_chunk_handler, nullptr, "seq_chunk_handler");
  rt.stream_read = Resolve(rt, tv.stream_read, nullptr, "stream_read");

  rt.lua_tolstring = Resolve(rt, tv.lua_tolstring, nullptr, "lua_tolstring");
  rt.lua_pushcclosure = Resolve(rt, tv.lua_pushcclosure, nullptr, "lua_pushcclosure");
  rt.lua_load = Resolve(rt, tv.lua_load, nullptr, "lua_load");
  rt.lua_pcall = Resolve(rt, tv.lua_pcall, nullptr, "lua_pcall");
  rt.lua_pushlstring = Resolve(rt, tv.lua_pushlstring, nullptr, "lua_pushlstring");
  rt.audio_post = Resolve(rt, tv.audio_post, &rt.audio_post_by_sig, "audio_post");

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
  if (count > 64) count = 64;  // sanity cap (engine caps at 49)

  const std::uintptr_t array = mgr + rt.tv->luna_vm_state_array_offset;
  std::size_t n = 0;
  for (std::uint32_t i = 0; i < count && n < max; ++i) {
    std::uintptr_t state = 0;
    if (SafeReadPtr(array + static_cast<std::uintptr_t>(i) * sizeof(std::uintptr_t), state) &&
        state != 0) {
      out[n++] = state;
    }
  }
  return n;
}

const Runtime& GetRuntime() { return g_runtime; }
void SetRuntime(const Runtime& rt) { g_runtime = rt; }

std::uint32_t ReadFrameCounter(const Runtime& rt, std::uintptr_t scheduler) {
  std::uint32_t v = 0;
  if (rt.tv != nullptr && scheduler != 0) {
    SafeReadU32(scheduler + static_cast<std::uintptr_t>(rt.tv->scheduler_frame_counter) * 4, v);
  }
  return v;
}

std::uint32_t ReadCurrentTask(const Runtime& rt, std::uintptr_t scheduler) {
  std::uint32_t v = 0;
  if (rt.tv != nullptr && scheduler != 0) {
    SafeReadU32(scheduler + static_cast<std::uintptr_t>(rt.tv->scheduler_current_task_index) * 4,
                v);
  }
  return v;
}

}  // namespace dbh
