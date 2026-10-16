#pragma once

#include <cstdint>

// A read-only heartbeat on the engine's runtime scheduler (the object driven by
// the frame dispatcher). It samples the frame counter and current FP task index
// from a worker thread and logs progress, so DBHook has a liveness signal even
// if a hook fails to install. The primary per-frame signal is the dispatcher
// detour (see hooks.h); this is a fallback/diagnostic.

namespace dbh {

// Starts sampling the scheduler resolved from the shared Runtime. Returns false
// only if the worker thread could not be created.
bool StartFrameWatch();
void StopFrameWatch();

// Most recent observation (0 / invalid until the first successful sample).
struct FrameSnapshot {
  std::uint32_t frame_counter;
  std::uint32_t current_task;
  bool valid;
};
FrameSnapshot LastFrameSnapshot();

}  // namespace dbh
