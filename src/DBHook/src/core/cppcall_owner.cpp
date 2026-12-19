// Variable-owner table: the (service, variable) -> owner bindings behind
// DBH.Dev.OwnerOf / DBH.Dev.GetVariable, split out of cppcall_diag.cpp. The owner is
// the pointer the engine itself passed on a sampled call; it is never
// synthesised, and it is only handed back while it is recent and alive.

#include "cppcall_internal.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "guard.h"
#include "hooks.h"
#include "log.h"
#include "process_util.h"

namespace dbh {
namespace {

// Variable owners. The `Get/Set*Variable*` family on the script-context
// container takes `(name, owner, ...)`, and that trailing lightuserdata is a
// real game object - it is the argument that must never be guessed: passing a
// service handle where an object is expected faults the engine (see
// docs/history/phase3-journal.md S18.2). So instead of inventing one, we record the owner
// the engine itself passes, keyed by (service, variable name), and hand that
// same pointer back to Lua. The pointer is captured from a call the game made,
// never synthesised.
constexpr int kMaxVarOwners = 96;
// An owner is only valid while the engine is still using it. The pointer is
// captured from a call the game made, but the *object* behind it is destroyed
// when the scene changes, and handing such a pointer back after the fact is the
// same class of mistake as fabricating one: the engine's CppCall marshaller
// takes an object argument, reads the vtable pointer at `*(owner + 8)` and calls
// through it, so a freed owner faults the game. DBH 0.6.0 did exactly that with
// an owner it had cached ~3 minutes earlier and took the session down at the
// chapter transition (docs/history/phase3-journal.md S21). So a binding is only handed
// back while it is both recent enough and still structurally alive.
constexpr std::uint64_t kOwnerTtlFrames = 1800;  // ~30 s at 60 fps

struct VarOwner {
  std::uintptr_t service;
  std::uintptr_t owner;
  char name[80];
  char method[48];
  std::uint32_t hits;
  std::uint64_t last_frame;  // frame count when the engine last used it
  bool refused_logged;       // one line per binding when it stops being usable
};
VarOwner g_var_owners[kMaxVarOwners];
int g_var_owner_count = 0;
std::uint64_t g_var_owner_overflow = 0;
std::uint64_t g_var_owner_stale = 0;  // lookups refused: binding too old
std::uint64_t g_var_owner_dead = 0;   // lookups refused: owner not a live object
std::uint32_t g_var_owner_version = 0;  // bumped on every change; the bridge uses it

// The owner-liveness criterion (`FreshReadable` + `OwnerLooksLiveRaw`) lives in
// process_util so the offline probe_check test and this check share one source of
// truth for the S21 accept/reject boundary.

struct OwnerProbe {
  std::uintptr_t owner;
  bool live;
};

void OwnerProbeBody(void* ctx) {
  OwnerProbe* p = static_cast<OwnerProbe*>(ctx);
  p->live = OwnerLooksLiveRaw(p->owner);
}

}  // namespace

// The probe reads memory we have just validated, but the object could still be
// torn down underneath us between the query and the read, so it runs inside the
// guard: a fault here has its RIP inside this module, which is exactly what
// GuardRun recovers.
bool OwnerLooksLive(std::uintptr_t owner) {
  OwnerProbe p{owner, false};
  if (!GuardRun(&OwnerProbeBody, &p)) return false;
  return p.live;
}

void RecordVarOwner(std::uintptr_t service, const char* name, std::uintptr_t owner,
                    const char* method) {
  // service == 0 means the call did not carry a container handle; the Lua bridge
  // rejects it and HookVarOwnerCollect filters it, so do not spend a table slot
  // on a binding that can never be handed out.
  if (service == 0 || name == nullptr || owner == 0) return;
  for (int i = 0; i < g_var_owner_count; ++i) {
    if (g_var_owners[i].service == service && std::strcmp(g_var_owners[i].name, name) == 0) {
      VarOwner& e = g_var_owners[i];
      if (e.owner != owner) {
        e.owner = owner;
        ++g_var_owner_version;  // a rebind is worth republishing
      }
      if (method != nullptr && std::strcmp(e.method, method) != 0) {
        std::snprintf(e.method, sizeof(e.method), "%s", method);
        ++g_var_owner_version;  // a method change is worth republishing too
      }
      ++e.hits;
      e.last_frame = HookFrameCount();
      e.refused_logged = false;
      return;
    }
  }
  if (g_var_owner_count >= kMaxVarOwners) {
    ++g_var_owner_overflow;
    return;
  }
  VarOwner& e = g_var_owners[g_var_owner_count++];
  e.service = service;
  e.owner = owner;
  std::snprintf(e.name, sizeof(e.name), "%s", name);
  std::snprintf(e.method, sizeof(e.method), "%s", (method != nullptr) ? method : "");
  e.hits = 1;
  e.last_frame = HookFrameCount();
  e.refused_logged = false;
  ++g_var_owner_version;
}


std::uint32_t HookVarOwnerCount() {
  std::lock_guard<std::mutex> lock(CppSigMutex());
  return static_cast<std::uint32_t>(g_var_owner_count);
}

std::uint32_t HookVarOwnerVersion() {
  std::lock_guard<std::mutex> lock(CppSigMutex());
  return g_var_owner_version;
}

std::uint64_t HookVarOwnerOverflow() {
  std::lock_guard<std::mutex> lock(CppSigMutex());
  return g_var_owner_overflow;
}

std::uint64_t HookVarOwnerTtlFrames() { return kOwnerTtlFrames; }

std::uint64_t HookVarOwnerStaleCount() {
  std::lock_guard<std::mutex> lock(CppSigMutex());
  return g_var_owner_stale;
}

std::uint64_t HookVarOwnerDeadCount() {
  std::lock_guard<std::mutex> lock(CppSigMutex());
  return g_var_owner_dead;
}

std::uint32_t HookVarOwnerLiveCount() {
  // Snapshot under the lock, then run the liveness probes outside it: a single
  // VirtualQuery can take hundreds of microseconds and must not stall the Lua
  // thread's owner recording (see HookVarOwnerCollect).
  VarOwner snap[kMaxVarOwners];
  int count = 0;
  {
    std::lock_guard<std::mutex> lock(CppSigMutex());
    count = g_var_owner_count;
    for (int i = 0; i < count; ++i) snap[i] = g_var_owners[i];
  }
  const std::uint64_t now = HookFrameCount();
  std::uint32_t n = 0;
  for (int i = 0; i < count; ++i) {
    const VarOwner& e = snap[i];
    if (e.service == 0 || e.owner == 0) continue;
    if (now > e.last_frame && (now - e.last_frame) > kOwnerTtlFrames) continue;
    if (!OwnerLooksLive(e.owner)) continue;
    ++n;
  }
  return n;
}

std::uint32_t HookVarOwnerCollect(HookVarOwnerView* out, std::uint32_t cap,
                                  std::uint32_t* version) {
  if (out == nullptr || cap == 0) return 0;

  // Snapshot under the lock. RecordVarOwner only rewrites this table on the Lua
  // thread, but the lookups can run from another thread, and the strings must
  // not be read while they can change.
  VarOwner snap[kMaxVarOwners];
  int count = 0;
  std::uint32_t table_version = 0;
  {
    std::lock_guard<std::mutex> lock(CppSigMutex());
    count = g_var_owner_count;
    table_version = g_var_owner_version;
    for (int i = 0; i < count; ++i) snap[i] = g_var_owners[i];
  }
  if (version != nullptr) *version = table_version;

  // Do not probe liveness here. In this host a single VirtualQuery can take
  // hundreds of microseconds, and the periodic publish used to spend 2.5-5 ms
  // on the game thread every 10 s even with only one or two bindings. The
  // published table is only a discovery aid: HookVarOwnerLookup still runs the
  // full stale + live classification before it hands an owner to a mod, so a
  // dead pointer cannot escape. Publish only the cheap TTL filter.
  const std::uint64_t now = HookFrameCount();
  std::uint32_t emitted = 0;
  for (int i = 0; i < count && emitted < cap; ++i) {
    const VarOwner& e = snap[i];
    if (e.service == 0 || e.name[0] == '\0' || e.owner == 0) continue;
    if (now > e.last_frame && (now - e.last_frame) > kOwnerTtlFrames) continue;
    HookVarOwnerView& v = out[emitted++];
    v.service = e.service;
    v.owner = e.owner;
    v.hits = e.hits;
    std::memcpy(v.name, e.name, sizeof(v.name));
    std::memcpy(v.method, e.method, sizeof(v.method));
  }
  return emitted;
}

// Enumerate the recorded (service, variable) -> owner bindings. The strings are
// copied into `out` while the owner lock is held, so the caller never dereferences
// live table storage that RecordVarOwner could rewrite underneath it. Only
// bindings that are still usable (recent and alive) are returned, so a published
// table never carries a pointer the engine could fault on.
bool HookVarOwnerAt(std::uint32_t index, HookVarOwnerView* out) {
  if (out == nullptr) return false;
  std::uintptr_t owner = 0;
  HookVarOwnerView view{};
  {
    std::lock_guard<std::mutex> lock(CppSigMutex());
    if (index >= static_cast<std::uint32_t>(g_var_owner_count)) return false;
    const VarOwner& e = g_var_owners[index];
    // service == 0, owner == 0 and the TTL check are cheap and stay under the
    // lock; the liveness probe (VirtualQuery) runs after the lock is dropped.
    if (e.service == 0 || e.owner == 0) return false;
    const std::uint64_t now = HookFrameCount();
    if (now > e.last_frame && (now - e.last_frame) > kOwnerTtlFrames) return false;
    owner = e.owner;
    view.service = e.service;
    view.owner = e.owner;
    view.hits = e.hits;
    std::memcpy(view.name, e.name, sizeof(view.name));
    std::memcpy(view.method, e.method, sizeof(view.method));
  }
  if (!OwnerLooksLive(owner)) return false;
  *out = view;
  return true;
}

// Resolve the owner the engine itself used for one (service, variable) pair.
// Returns false when the binding is stale or the object no longer looks live,
// which is the whole point: the caller must not hand the engine a dead pointer.
// Only the owner pointer is copied out; nothing may be dereferenced after the
// lock is dropped, so the one-line refusal report snapshots the fields it needs
// while the lock is still held.
bool HookVarOwnerLookup(std::uintptr_t service, const char* name, std::uintptr_t* owner) {
  if (service == 0 || name == nullptr) return false;

  // Snapshot the matching binding under the lock, then classify it OUTSIDE the
  // lock. ClassifyOwner ends in OwnerLooksLive, which walks page tables; doing
  // that while holding CppSigMutex would stall every CppCall that records an
  // owner (HookVarOwnerCollect deliberately avoids liveness for this reason).
  // If the entry changes during the liveness check (rare race), retry once.
  std::uintptr_t found_owner = 0;
  std::uint64_t found_last_frame = 0;
  bool found = false;

  for (int retry = 0; retry < 2; ++retry) {
    found = false;
    {
      std::lock_guard<std::mutex> lock(CppSigMutex());
      for (int i = 0; i < g_var_owner_count; ++i) {
        VarOwner& e = g_var_owners[i];
        if (e.service != service || std::strcmp(e.name, name) != 0) continue;
        found = true;
        found_owner = e.owner;
        found_last_frame = e.last_frame;
        break;  // the first match decides
      }
    }
    if (!found) return false;

    const std::uint64_t now = HookFrameCount();
    const bool stale = found_owner != 0 && now > found_last_frame &&
                       (now - found_last_frame) > kOwnerTtlFrames;
    // owner == 0 maps to Dead without probing; otherwise the liveness check runs
    // here, outside the lock.
    const bool dead = found_owner == 0 || (!stale && !OwnerLooksLive(found_owner));
    if (!dead && !stale) {
      if (owner != nullptr) *owner = found_owner;
      return true;
    }

    // Re-lock to bump the counters and preserve the one-shot refusal report. If
    // the binding changed while the probe ran, retry (unless this is the last attempt).
    bool refused = false;
    const bool refused_stale = stale;
    const std::uint64_t refused_age = stale ? (now - found_last_frame) : 0;
    const std::uintptr_t refused_owner = found_owner;
    const std::uintptr_t refused_service = service;
    char refused_name[80] = {0};
    std::snprintf(refused_name, sizeof(refused_name), "%s", name);
    bool retry_now = false;
    {
      std::lock_guard<std::mutex> lock(CppSigMutex());
      for (int i = 0; i < g_var_owner_count; ++i) {
        VarOwner& e = g_var_owners[i];
        if (e.service != service || std::strcmp(e.name, name) != 0) continue;
        // If the entry changed during our liveness check, retry from the start.
        if (e.owner != found_owner || e.last_frame != found_last_frame) {
          if (retry == 0) {
            retry_now = true;
            break;
          }
          return false;  // last attempt, give up
        }
        if (stale) {
          ++g_var_owner_stale;
        } else {
          ++g_var_owner_dead;
        }
        if (!e.refused_logged) {
          e.refused_logged = true;
          refused = true;
        }
        break;
      }
    }
    if (retry_now) continue;
    if (refused) {
      if (refused_stale) {
        LogInfo("cppvar: owner for \"%s\" is %llu frames old (ttl %llu); read refused "
                "(svc=0x%llx)",
                refused_name, static_cast<unsigned long long>(refused_age),
                static_cast<unsigned long long>(kOwnerTtlFrames),
                static_cast<unsigned long long>(refused_service));
      } else {
        LogInfo("cppvar: owner 0x%llx for \"%s\" is no longer a live object; read refused "
                "(svc=0x%llx)",
                static_cast<unsigned long long>(refused_owner), refused_name,
                static_cast<unsigned long long>(refused_service));
      }
    }
    // If we get here and the entry didn't change, we're done.
    return false;
  }
  return false;  // Retry exhausted
}

}  // namespace dbh