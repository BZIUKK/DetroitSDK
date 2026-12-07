#include "lua_internal.h"

#include "nav_query.h"

namespace dbh {

// navpath(sx, sy, sz, ex, ey, ez [, profile]) -> status, count, length, ms
// Runs the engine's route query (nav/nav_query.h). Status >= 0 is the engine's
// path status; negative values are NavQueryError. Points are read afterwards
// with navpoint, one at a time, so a 128-point route never needs a large Lua
// stack.
int LuaNavFindPath(void* L) {
  float a[6] = {};
  for (int i = 0; i < 6; ++i) {
    if (!LuaArgNum(L, i + 1, a[i])) {
      return LuaPushNumber(L, static_cast<float>(kNavErrUnavailable)) ? 1 : 0;
    }
  }
  float pf = static_cast<float>(kNavDefaultProfile);
  if (!LuaArgNum(L, 7, pf)) pf = static_cast<float>(kNavDefaultProfile);
  const NavQueryResult r = NavQueryFindPath(a, a + 3, static_cast<int>(pf));
  int pushed = 0;
  if (LuaPushNumber(L, static_cast<float>(r.status))) ++pushed; else return pushed;
  if (LuaPushNumber(L, static_cast<float>(r.count))) ++pushed; else return pushed;
  if (LuaPushNumber(L, r.length)) ++pushed; else return pushed;
  if (LuaPushNumber(L, r.ms)) ++pushed;
  return pushed;
}

// navpoint(i) -> x, y, z of point i (1-based) of the last query, or nothing.
int LuaNavPoint(void* L) {
  float fi = 0.0f;
  if (!LuaArgNum(L, 1, fi)) return 0;
  const int i = static_cast<int>(fi) - 1;
  const NavQueryResult& r = NavQueryLast();
  if (i < 0 || i >= r.count) return 0;
  int pushed = 0;
  for (int k = 0; k < 3; ++k) {
    if (!LuaPushNumber(L, r.points[i][k])) return pushed;
    ++pushed;
  }
  return pushed;
}

// navavailable() -> true|false
int LuaNavAvailable(void* L) { return LuaPushBool(L, NavQueryAvailable()) ? 1 : 0; }

}  // namespace dbh
