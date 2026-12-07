#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "check.h"
#include "guard.h"
#include "nav_query.h"
#include "tests.h"

// The navmesh route query with fake engine entry points laid out like the
// demo's: the AI_CORE_SERVICE pointer, manager, instance and solver context;
// a projection that registers the result and stores the instance; a solver
// that fills the path object. Checks the arguments the engine would see, the
// copied points and length, the release of every observer, each early exit,
// and the fault latch. No game process is involved.

namespace {

using namespace dbh;

struct alignas(16) Blob {
  unsigned char b[0x400] = {};
};

struct Fake {
  Blob svc, mgr, instance;
  std::uintptr_t svc_ptr = 0;  // the "global"
  unsigned char ctx_marker = 0;
  bool project_ok = true;
  bool project_stores_instance = true;
  std::uint32_t points = 3;
  std::uint32_t status = 0;
  bool fault_in_solve = false;

  int inits = 0;
  std::vector<void*> init_parts;
  int projects = 0;
  void* project_instances = nullptr;
  void* project_result = nullptr;
  float project_pos[4] = {};
  int solves = 0;
  void* solve_ctx = nullptr;
  int solve_profile = -1;
  int solve_region = 0;
  float solve_start[4] = {};
  float solve_end[4] = {};
  std::uint32_t path_status_before = 0;
  float path_half_before = 0.0f;
  std::vector<void*> released;
};

Fake* g_fake = nullptr;

void* FakeInit(void* part) {
  ++g_fake->inits;
  g_fake->init_parts.push_back(part);
  // Mark the embedded result's observer as built, like the engine does.
  std::memset(static_cast<unsigned char*>(part) + 0x20 + 0x60, 0, 8);
  return part;
}

bool FakeProject(void* instances, const float* pos, void* result, int arg) {
  ++g_fake->projects;
  g_fake->project_instances = instances;
  g_fake->project_result = result;
  std::memcpy(g_fake->project_pos, pos, sizeof(g_fake->project_pos));
  (void)arg;
  if (!g_fake->project_ok) return false;
  if (g_fake->project_stores_instance) {
    const std::uintptr_t inst = reinterpret_cast<std::uintptr_t>(&g_fake->instance);
    std::memcpy(static_cast<unsigned char*>(result) + kNavResultInstance, &inst, sizeof(inst));
  }
  return true;
}

std::uint32_t* FakeSolve(void* ctx, std::uint32_t* status, void* path, int profile, int region) {
  ++g_fake->solves;
  g_fake->solve_ctx = ctx;
  g_fake->solve_profile = profile;
  g_fake->solve_region = region;
  auto* p = static_cast<unsigned char*>(path);
  std::memcpy(g_fake->solve_start, p + 0x00, 16);
  std::memcpy(g_fake->solve_end, p + 0x10, 16);
  std::memcpy(&g_fake->path_status_before, p + kNavPathStatus, 4);
  std::memcpy(&g_fake->path_half_before, p + kNavPathHalf, 4);
  if (g_fake->fault_in_solve) {
    volatile int* bad = nullptr;
    *bad = 1;
  }
  for (std::uint32_t i = 0; i < g_fake->points && i < 200; ++i) {
    if (i >= 128) break;  // the engine's array holds 128
    float pt[4] = {static_cast<float>(i) * 3.0f, 1.0f, static_cast<float>(i) * 4.0f, 0.0f};
    std::memcpy(p + kNavPathPoints + i * 16, pt, 16);
  }
  std::memcpy(p + kNavPathCount, &g_fake->points, 4);
  std::memcpy(p + kNavPathStatus, &g_fake->status, 4);
  const float ms = 1.5f;
  std::memcpy(p + kNavPathMs, &ms, 4);
  *status = g_fake->status;
  return status;
}

void FakeRelease(void* observer) { g_fake->released.push_back(observer); }

NavQueryFns Wire(Fake& f) {
  g_fake = &f;
  f.svc_ptr = reinterpret_cast<std::uintptr_t>(&f.svc);
  const std::uintptr_t mgr = reinterpret_cast<std::uintptr_t>(&f.mgr);
  std::memcpy(f.svc.b + kNavSvcManager, &mgr, sizeof(mgr));
  const std::uintptr_t ctx = reinterpret_cast<std::uintptr_t>(&f.ctx_marker);
  std::memcpy(f.instance.b + kNavInstanceContext, &ctx, sizeof(ctx));
  NavQueryFns fns;
  fns.service_global = reinterpret_cast<std::uintptr_t>(&f.svc_ptr);
  fns.project = reinterpret_cast<std::uintptr_t>(&FakeProject);
  fns.path_init = reinterpret_cast<std::uintptr_t>(&FakeInit);
  fns.path_solve = reinterpret_cast<std::uintptr_t>(&FakeSolve);
  fns.observer_release = reinterpret_cast<std::uintptr_t>(&FakeRelease);
  return fns;
}

const float kStart[3] = {1.0f, 2.0f, 3.0f};
const float kEnd[3] = {10.0f, 2.5f, -4.0f};

bool Near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

}  // namespace

void RunNavQueryTests() {
  NavQueryResetForTest();

  // Unresolved anchors: unavailable, and nothing is called.
  {
    NavQueryFns none;
    CHECK_EQ(NavQueryFindPathWith(none, kStart, kEnd, 2).status, kNavErrUnavailable);
    // The production runtime stub resolves nothing either.
    CHECK(!NavQueryAvailable());
  }

  // A route: arguments, copied points, length, time, and every release.
  {
    Fake f;
    const NavQueryFns fns = Wire(f);
    const NavQueryResult r = NavQueryFindPathWith(fns, kStart, kEnd, 2);
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.count, 3);
    CHECK(Near(r.points[2][0], 6.0f) && Near(r.points[2][1], 1.0f) && Near(r.points[2][2], 8.0f));
    CHECK(Near(r.length, 10.0f));  // two horizontal steps of 5 m
    CHECK(Near(r.ms, 1.5f));
    CHECK_EQ(f.inits, 2);
    CHECK_EQ(f.projects, 1);
    CHECK(f.project_instances == f.mgr.b + kNavMgrInstances);
    CHECK(Near(f.project_pos[0], 1.0f) && Near(f.project_pos[2], 3.0f) && f.project_pos[3] == 0.0f);
    // The projection result is the host path's first embedded result.
    CHECK(f.project_result == static_cast<unsigned char*>(f.init_parts[1]) +
                                  (kNavPathResultA - kNavPathInitPart));
    CHECK(f.solve_ctx == &f.ctx_marker);
    CHECK_EQ(f.solve_profile, 2);
    CHECK_EQ(f.solve_region, kNavRegionAny);
    CHECK(Near(f.solve_start[0], 1.0f) && Near(f.solve_end[2], -4.0f) && f.solve_end[3] == 0.0f);
    CHECK_EQ(f.path_status_before, 7u);
    CHECK(Near(f.path_half_before, 0.5f));
    // Four observers released, including the one the projection registered.
    CHECK_EQ(f.released.size(), std::size_t{4});
    bool released_projection = false;
    for (void* o : f.released) {
      if (o == static_cast<unsigned char*>(f.project_result) + 0x30) released_projection = true;
    }
    CHECK(released_projection);
    // The last result is kept for point readback.
    CHECK_EQ(NavQueryLast().count, 3);
  }

  // Engine statuses pass through, and points are capped at 128.
  {
    Fake f;
    f.status = 11;
    f.points = 0;
    const NavQueryFns fns = Wire(f);
    const NavQueryResult r = NavQueryFindPathWith(fns, kStart, kEnd, 2);
    CHECK_EQ(r.status, 11);
    CHECK_EQ(r.count, 0);
    CHECK(Near(r.length, 0.0f));
  }
  {
    Fake f;
    f.status = 4;
    f.points = 500;
    const NavQueryFns fns = Wire(f);
    const NavQueryResult r = NavQueryFindPathWith(fns, kStart, kEnd, 2);
    CHECK_EQ(r.status, 4);
    CHECK_EQ(r.count, kNavMaxPoints);
  }

  // An out-of-range profile falls back to the walking controller's.
  {
    Fake f;
    const NavQueryFns fns = Wire(f);
    NavQueryFindPathWith(fns, kStart, kEnd, 9);
    CHECK_EQ(f.solve_profile, kNavDefaultProfile);
    NavQueryFindPathWith(fns, kStart, kEnd, 0);
    CHECK_EQ(f.solve_profile, 0);
  }

  // No service yet: nothing initialised, nothing released.
  {
    Fake f;
    const NavQueryFns fns = Wire(f);
    f.svc_ptr = 0;
    CHECK_EQ(NavQueryFindPathWith(fns, kStart, kEnd, 2).status, kNavErrNoService);
    CHECK_EQ(f.inits, 0);
    CHECK(f.released.empty());
  }

  // No navmesh manager.
  {
    Fake f;
    const NavQueryFns fns = Wire(f);
    std::memset(f.svc.b + kNavSvcManager, 0, 8);
    CHECK_EQ(NavQueryFindPathWith(fns, kStart, kEnd, 2).status, kNavErrNoNavmesh);
    CHECK(f.released.empty());
  }

  // Projection fails, or succeeds without an instance: no solve, but the
  // initialised path objects are still released.
  {
    Fake f;
    f.project_ok = false;
    const NavQueryFns fns = Wire(f);
    CHECK_EQ(NavQueryFindPathWith(fns, kStart, kEnd, 2).status, kNavErrProjection);
    CHECK_EQ(f.solves, 0);
    CHECK_EQ(f.released.size(), std::size_t{4});
  }
  {
    Fake f;
    f.project_stores_instance = false;
    const NavQueryFns fns = Wire(f);
    CHECK_EQ(NavQueryFindPathWith(fns, kStart, kEnd, 2).status, kNavErrProjection);
    CHECK_EQ(f.solves, 0);
    CHECK_EQ(f.released.size(), std::size_t{4});
  }

  // An instance without a solver context.
  {
    Fake f;
    const NavQueryFns fns = Wire(f);
    std::memset(f.instance.b + kNavInstanceContext, 0, 8);
    CHECK_EQ(NavQueryFindPathWith(fns, kStart, kEnd, 2).status, kNavErrNoNavmesh);
    CHECK_EQ(f.solves, 0);
    CHECK_EQ(f.released.size(), std::size_t{4});
  }

  // A fault in the engine is recovered, reported, and latches the query off.
  const bool guard_was_enabled = GuardEnabled();
  const bool guard = GuardInstall();
  CHECK(guard);
  if (guard) {
    GuardSetEnabled(true);
    Fake f;
    f.fault_in_solve = true;
    const NavQueryFns fns = Wire(f);
    const NavQueryResult r = NavQueryFindPathWith(fns, kStart, kEnd, 2);
    CHECK_EQ(r.status, kNavErrFault);
    CHECK_EQ(r.count, 0);
    CHECK(NavQueryLatched());
    Fake g;
    const NavQueryFns fns2 = Wire(g);
    CHECK_EQ(NavQueryFindPathWith(fns2, kStart, kEnd, 2).status, kNavErrUnavailable);
    CHECK_EQ(g.solves, 0);
    GuardSetEnabled(guard_was_enabled);
  }

  NavQueryResetForTest();
  g_fake = nullptr;
}
