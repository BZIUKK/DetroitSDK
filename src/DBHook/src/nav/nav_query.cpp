#include "nav_query.h"

#include <atomic>
#include <cmath>
#include <cstring>

#include "config.h"
#include "guard.h"
#include "log.h"
#include "runtime.h"

namespace dbh {
namespace {

using ProjectFn = bool (*)(void* instances, const float* pos, void* result, int arg);
using PathInitFn = void* (*)(void* part);
using SolveFn = std::uint32_t* (*)(void* ctx, std::uint32_t* status, void* path, int profile,
                                   int region);
using ReleaseFn = void (*)(void* observer);

// Two path objects: the route itself, and a host whose first embedded
// projection result receives the start's projection (the init call builds it
// exactly as the engine builds its stack result). Static, 16-byte aligned (the
// engine uses aligned SSE loads), and only ever touched on the Lua thread.
struct alignas(16) PathObject {
  unsigned char bytes[kNavPathSize];
};
PathObject g_path;
PathObject g_host;

NavQueryResult g_last;
std::atomic<bool> g_latched{false};
std::atomic<bool> g_busy{false};

template <typename T>
T& At(PathObject& p, std::uintptr_t off) {
  return *reinterpret_cast<T*>(p.bytes + off);
}

struct QueryCtx {
  const NavQueryFns* fns;
  const float* start;
  const float* end;
  int profile;
  NavQueryResult* out;
  bool initialised;  // both path objects initialised: release must run
};

void Body(void* p) {
  QueryCtx& q = *static_cast<QueryCtx*>(p);
  NavQueryResult& out = *q.out;
  const NavQueryFns& f = *q.fns;

  std::uintptr_t svc = 0;
  std::memcpy(&svc, reinterpret_cast<const void*>(f.service_global), sizeof(svc));
  if (svc == 0) {
    out.status = kNavErrNoService;
    return;
  }
  std::uintptr_t mgr = 0;
  std::memcpy(&mgr, reinterpret_cast<const void*>(svc + kNavSvcManager), sizeof(mgr));
  if (mgr == 0) {
    out.status = kNavErrNoNavmesh;
    return;
  }

  // As FUN_140764530: count and segment zero, init the +0x850 part, status 7,
  // +0x960..+0x980 zero, 0.5 at +0x984. The host only needs the init.
  std::memset(&g_path, 0, sizeof(g_path));
  std::memset(&g_host, 0, sizeof(g_host));
  const auto init = reinterpret_cast<PathInitFn>(f.path_init);
  init(g_path.bytes + kNavPathInitPart);
  init(g_host.bytes + kNavPathInitPart);
  q.initialised = true;
  At<std::uint32_t>(g_path, kNavPathStatus) = 7;
  At<float>(g_path, kNavPathHalf) = 0.5f;

  alignas(16) float pos[4] = {q.start[0], q.start[1], q.start[2], 0.0f};
  void* result = g_host.bytes + kNavPathResultA;
  const auto project = reinterpret_cast<ProjectFn>(f.project);
  if (!project(reinterpret_cast<void*>(mgr + kNavMgrInstances), pos, result, 0)) {
    out.status = kNavErrProjection;
    return;
  }
  std::uintptr_t instance = 0;
  std::memcpy(&instance, static_cast<unsigned char*>(result) + kNavResultInstance,
              sizeof(instance));
  if (instance == 0) {
    out.status = kNavErrProjection;
    return;
  }
  std::uintptr_t ctx = 0;
  std::memcpy(&ctx, reinterpret_cast<const void*>(instance + kNavInstanceContext), sizeof(ctx));
  if (ctx == 0) {
    out.status = kNavErrNoNavmesh;
    return;
  }

  float* s = &At<float>(g_path, 0x00);
  float* e = &At<float>(g_path, 0x10);
  s[0] = q.start[0], s[1] = q.start[1], s[2] = q.start[2], s[3] = 0.0f;
  e[0] = q.end[0], e[1] = q.end[1], e[2] = q.end[2], e[3] = 0.0f;

  std::uint32_t status = 0xffffffffu;
  const auto solve = reinterpret_cast<SolveFn>(f.path_solve);
  solve(reinterpret_cast<void*>(ctx), &status, g_path.bytes, q.profile, kNavRegionAny);

  out.status = static_cast<int>(status);
  out.ms = At<float>(g_path, kNavPathMs);
  std::uint32_t n = At<std::uint32_t>(g_path, kNavPathCount);
  if (n > static_cast<std::uint32_t>(kNavMaxPoints)) n = kNavMaxPoints;
  out.count = static_cast<int>(n);
  float length = 0.0f;
  for (std::uint32_t i = 0; i < n; ++i) {
    const float* pt = &At<float>(g_path, kNavPathPoints + i * 16u);
    out.points[i][0] = pt[0];
    out.points[i][1] = pt[1];
    out.points[i][2] = pt[2];
    if (i > 0) {
      const float dx = pt[0] - out.points[i - 1][0];
      const float dz = pt[2] - out.points[i - 1][2];
      length += std::sqrt(dx * dx + dz * dz);
    }
  }
  out.length = length;
}

struct ReleaseCtx {
  const NavQueryFns* fns;
};

// As the engine's teardown: both path objects' observers. Releasing one that
// never registered is a no-op in the engine's release.
void ReleaseBody(void* p) {
  const NavQueryFns& f = *static_cast<ReleaseCtx*>(p)->fns;
  const auto release = reinterpret_cast<ReleaseFn>(f.observer_release);
  release(g_host.bytes + kNavPathObserverB);
  release(g_host.bytes + kNavPathObserverA);
  release(g_path.bytes + kNavPathObserverB);
  release(g_path.bytes + kNavPathObserverA);
}

bool FnsComplete(const NavQueryFns& f) {
  return f.service_global != 0 && f.project != 0 && f.path_init != 0 && f.path_solve != 0 &&
         f.observer_release != 0;
}

NavQueryFns RuntimeFns() {
  const Runtime& rt = GetRuntime();
  NavQueryFns f;
  f.service_global = rt.nav_ai_core_service;
  f.project = rt.nav_project;
  f.path_init = rt.nav_path_init;
  f.path_solve = rt.nav_path_solve;
  f.observer_release = rt.nav_observer_release;
  return f;
}

}  // namespace

bool NavQueryEnabled() { return ConfigGetBool("nav_query", "DBH_NAV_QUERY", true); }

bool NavQueryAvailable() {
  return NavQueryEnabled() && !g_latched.load(std::memory_order_relaxed) &&
         FnsComplete(RuntimeFns());
}

NavQueryResult NavQueryFindPathWith(const NavQueryFns& fns, const float start[3],
                                    const float end[3], int profile) {
  NavQueryResult out;
  if (!FnsComplete(fns) || g_latched.load(std::memory_order_relaxed)) {
    out.status = kNavErrUnavailable;
    g_last = out;
    return out;
  }
  if (g_busy.exchange(true, std::memory_order_acquire)) {
    out.status = kNavErrBusy;
    return out;  // g_last belongs to the running query
  }
  if (profile < 0 || profile > 4) profile = kNavDefaultProfile;

  QueryCtx q{&fns, start, end, profile, &out, false};
  const bool ok = GuardRunRecoveringForeign(&Body, &q, true);
  bool released = true;
  if (q.initialised) {
    ReleaseCtx r{&fns};
    released = GuardRunRecoveringForeign(&ReleaseBody, &r, true);
  }
  if (!ok || !released) {
    g_latched.store(true, std::memory_order_relaxed);
    out = NavQueryResult{};
    out.status = kNavErrFault;
    LogError("nav_query: the engine faulted during a route query (%s); the query is off "
             "for this session.",
             ok ? "release" : "solve");
  }
  g_last = out;
  g_busy.store(false, std::memory_order_release);
  return out;
}

NavQueryResult NavQueryFindPath(const float start[3], const float end[3], int profile) {
  if (!NavQueryEnabled()) {
    NavQueryResult out;
    g_last = out;
    return out;
  }
  return NavQueryFindPathWith(RuntimeFns(), start, end, profile);
}

const NavQueryResult& NavQueryLast() { return g_last; }

bool NavQueryLatched() { return g_latched.load(std::memory_order_relaxed); }

void NavQueryResetForTest() {
  g_latched.store(false, std::memory_order_relaxed);
  g_busy.store(false, std::memory_order_relaxed);
  g_last = NavQueryResult{};
}

}  // namespace dbh
