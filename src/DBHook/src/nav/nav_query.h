#pragma once

#include <cstdint>

// Navmesh route query: the engine's own path query, run on a mod's request.
//
// The engine computes a route between two points without moving anyone: it
// projects the start onto the navmesh (which also yields the solver context),
// then solves into a 0x990-byte path object. This module repeats what the
// engine's own synchronous caller (FUN_140764530 on the demo) does, with its
// own path objects, copies the points out and releases every navmesh
// registration before returning. Nothing is kept between calls.
//
// It calls engine code, so it runs only on the Lua thread (Lua natives always
// do), never re-entrantly, and under a guard that turns an engine fault into an
// error. After any fault it latches off for the rest of the session, because a
// fault can leave a registration pointing into its buffers.
//
// See docs/hooks.md S7.4 and the anchors in version_db.h.

namespace dbh {

constexpr int kNavMaxPoints = 128;

// Negative results are ours; zero and above are the engine's path status.
// Engine statuses seen in the solver: 0 found (or straight line), 4 cut off at
// 127 polygons (points still built), 8 start not on the navmesh, 9 end not on
// the navmesh, 10 start and end in different regions, 11 no route.
enum NavQueryError : int {
  kNavErrUnavailable = -1,  // disabled by config, anchors unresolved, or latched off
  kNavErrNoService = -2,    // AI_CORE_SERVICE not created yet
  kNavErrNoNavmesh = -3,    // no navmesh manager
  kNavErrProjection = -4,   // start not within 8 m of any navmesh instance
  kNavErrFault = -5,        // the engine faulted; the query is now latched off
  kNavErrBusy = -6,         // re-entered while a query was running
};

struct NavQueryResult {
  int status = kNavErrUnavailable;
  int count = 0;        // points copied (the engine caps a path at 128)
  float length = 0.0f;  // horizontal length over the points, metres
  float ms = 0.0f;      // the engine's own solve time
  float points[kNavMaxPoints][3] = {};
};

// The engine entry points. Addresses, so a test can supply fakes.
struct NavQueryFns {
  std::uintptr_t service_global = 0;  // address of the AI_CORE_SERVICE pointer
  std::uintptr_t project = 0;
  std::uintptr_t path_init = 0;
  std::uintptr_t path_solve = 0;
  std::uintptr_t observer_release = 0;
};

// Engine-side layout (demo). Exposed for the tests.
constexpr std::uintptr_t kNavSvcManager = 0x160;       // AI_CORE_SERVICE -> navmesh manager
constexpr std::uintptr_t kNavMgrInstances = 0x1a0;     // manager -> instance list (projection arg)
constexpr std::uintptr_t kNavInstanceContext = 0x50;   // instance -> solver context
constexpr std::size_t kNavPathSize = 0x990;
constexpr std::uintptr_t kNavPathPoints = 0x20;
constexpr std::uintptr_t kNavPathCount = 0x820;
constexpr std::uintptr_t kNavPathInitPart = 0x850;
constexpr std::uintptr_t kNavPathResultA = 0x870;      // projection result built by init
constexpr std::uintptr_t kNavPathObserverA = 0x8a0;    // result A + 0x30
constexpr std::uintptr_t kNavPathObserverB = 0x910;    // result B + 0x30
constexpr std::uintptr_t kNavPathStatus = 0x950;
constexpr std::uintptr_t kNavPathMs = 0x980;
constexpr std::uintptr_t kNavPathHalf = 0x984;
constexpr std::uintptr_t kNavResultInstance = 0x60;
constexpr int kNavRegionAny = -2;
constexpr int kNavDefaultProfile = 2;  // the walking controller's cost profile

// Config `nav_query` / DBH_NAV_QUERY (default on).
bool NavQueryEnabled();

// Enabled, every anchor resolved, and not latched off by a fault.
bool NavQueryAvailable();

// Run one query with the resolved runtime anchors.
NavQueryResult NavQueryFindPath(const float start[3], const float end[3], int profile);

// The same with explicit entry points (tests).
NavQueryResult NavQueryFindPathWith(const NavQueryFns& fns, const float start[3],
                                    const float end[3], int profile);

// The last result, for point readback from Lua.
const NavQueryResult& NavQueryLast();

// Test hooks.
bool NavQueryLatched();
void NavQueryResetForTest();

}  // namespace dbh
