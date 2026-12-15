#include "dbhsdk/version_db.h"

#include <cctype>

#include "dbhsdk/aob.h"
#include "dbhsdk/version.h"

namespace dbhsdk {
namespace {

bool EqualsIgnoreCase(const char* a, const char* b) {
  while (*a && *b) {
    if (std::tolower(static_cast<unsigned char>(*a)) !=
        std::tolower(static_cast<unsigned char>(*b))) {
      return false;
    }
    ++a;
    ++b;
  }
  return *a == *b;
}

// Values recovered in Phase 1/3 (docs/script-model.md S3.4, docs/history/phase3-journal.md).
//
//   FUN_1405c40a0 -> 0x5C40A0   DAT_142a171e8 -> 0x2A171E8
//   DAT_142a14978 -> 0x2A14978  DAT_142a14110 -> 0x2A14110
//   DAT_142a14358 -> 0x2A14358
//   FUN_14045e8a0 -> 0x45E8A0   FUN_1404341b0 -> 0x4341B0
//   0x140549e90   -> 0x549E90   FUN_140549c30 -> 0x549C30
//   0x1405c41af   -> 0x5C41AF   (task-index advance inside the dispatcher)

constexpr TargetVersion kTargets[] = {
    {
        "ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF",
        "DetroitBecomeHuman.exe Steam 01.00 (ICE 8.0.4.Fix retail)",

        // frame_dispatcher
        {0x5C40A0,
         "48 89 74 24 10 57 48 83 EC 20 33 F6 48 8B F9 89 31 8B 01 3D 90 00 00 00 "
         "0F 83 ?? ?? ?? ??",
         0},
        // frame_task_advance (INC dword [RDI]; MOV EAX,[RDI]; CMP EAX,0x90)
        {0x5C41AF, "83 43 0C FF 8B 43 0C 75 03 89 73 08 FF 07 8B 07 3D 90 00 00 00", 0x0C},

        // runtime_context (data global; RVA-only)
        {0x2A171E8, nullptr, 0},
        0x8,     // runtime_scheduler_field_offset
        0x0,     // scheduler_current_task_index  (dword index 0)
        0x1564,  // scheduler_frame_counter       (dword index)

        // luna_vm_manager (data global): *global is the manager object
        {0x2A14978, nullptr, 0},
        0x54,  // luna_vm_state_count_offset   (dword; live lua_State count)
        0x58,  // luna_vm_state_array_offset   (lua_State*[count])
        // gs_vm_service (data global)
        {0x2A14110, nullptr, 0},
        // gcp_script_event (data global)
        {0x2A14358, nullptr, 0},
        // gcp_script_event_registrar. The wildcarded large-frame prologue is
        // shared by 263 sites; the exact prefix below is the image-unique tail
        // (FUN_14045e8a0).
        {0x45E8A0,
         "48 8B C4 57 48 81 EC D0 00 00 00 48 C7 44 24 20 FE FF FF FF 48 89 58 18 33 DB "
         "89 58 08 48 8B 0D AC 63",
         0},
        // gcp_script_event_accessor. Same story: 295 sites carry the wildcarded
        // prologue, so the signature extends to the unique exact tail
        // (FUN_1404341b0).
        {0x4341B0,
         "4C 8B DC 57 48 81 EC 80 00 00 00 49 C7 43 98 FE FF FF FF 49 89 5B 08 48 8B 05 "
         "8A 01",
         0},
        // cpp_call_handler
        {0x549E90, "48 8B D1 48 8B 0D ?? ?? ?? ?? 48 85 C9 0F 85 ?? ?? ?? ??", 0},
        // send_event. The 26-byte prologue is shared by 9 sites; extend to the
        // image-unique 40-byte exact prefix (FUN_140549c30).
        {0x549C30,
         "40 55 56 57 41 56 41 57 48 8D 6C 24 C9 48 81 EC D0 00 00 00 48 C7 45 C7 FE "
         "FF FF FF 48 89 9C 24 10 01 00 00 48 8B F1 48",
         0},

        // --- Lua 5.1 C API (embedded in the exe; share prologues, so their
        // signatures extend past the register-save block to stay unique). ---
        // lua_tolstring(L, idx, len)
        {0x6B2FE0,
         "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 20 "
         "49 8B F0 8B EA 48 8B F9",
         0},
        // lua_pushcclosure(L, fn, n)
        {0x6B3690,
         "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 20 48 8B EA 49 63 F8 "
         "48 8B D1 48 8B D9",
         0},
        // lua_load(L, reader, data, chunkname) — the game inlines
        // luaL_loadbuffer and calls lua_load with lauxlib's getS reader.
        {0x6B4750,
         "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 81 EC 80 "
         "00 00 00 4C 8B F2 48 8B E9 48 8B D1",
         0},
        // lua_pcall(L, nargs, nresults, errfunc)
        {0x6B4640,
         "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 40 "
         "44 8B F2 48 8B F9 48 8B D1 41 8B F1",
         0},

        // lua_pushlstring(L, s, len). Unique 40-byte prefix; DBH.Audio uses it
        // for hashes, names and stats.
        {0x6B3440,
         "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 20 48 8B EA 48 8B F9 "
         "48 8B D1 49 8B F0 48 8B 0D 11 15 36 02",
         0},

        // Native audio post wrapper FUN_1406aeca0 (engine vtable +0xA8). Unique
        // 27-byte prefix; EDX is the ComSoundEvent hash. Optional anchor.
        {0x6AECA0,
         "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 40 F3 0F 10 44 24 78 "
         "48",
         0},

        // SEQ_CHK chunk handler FUN_14071ba10 (SEQUENCE type 0x10C0, chunk idx
        // 0xd). RCX = stream object (u32 total size@+0x00, ring base@+0x18,
        // ring capacity@+0x24, read cursor@+0x28, producer peer@+0x30 whose
        // +0x28 is the fill level). Optional
        // anchor for seq_patch; see docs/sequence-patch.md. The 0x37-byte entry
        // prologue is shared with the sibling handlers at 0x71AFF0/0x71B6E0;
        // uniqueness only comes from the first call displacement (+0x37), which
        // the signature carries through its tail. Offset 0 (DBHSDK verifies the
        // signature at anchor - aob_offset, so the match must start at the
        // entry). Verified image-unique.
        {0x71BA10,
         "40 55 53 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 E1 48 81 EC A8 00 00 00 "
         "48 C7 45 CF FE FF FF FF 0F 29 B4 24 90 00 00 00 4C 8B EA 48 8B F9 48 81 C2 "
         "42 02 00 00 E8 65 CA E8 FF 49 8D 95 44 02 00 00 48 8B CF E8 86 C9 E8 FF 49 "
         "8D 95 C8 01 00 00 48 8B CF E8 27 18 01 00",
         0},

        // Ring-stream read primitive FUN_1405A8040(stream, dst, n) — the
        // generic consumer of every ring-buffered stream, the deterministic
        // patch point for seq_patch (ring bytes ahead of the parser cursor).
        // Starts with `test r8d,r8d; je` (null-n early-out); 26-byte prefix
        // verified image-unique. Optional anchor.
        {0x5A8040,
         "45 85 C0 0F 84 D9 00 00 00 48 89 5C 24 18 48 89 6C 24 20 41 56 48 83 EC 20",
         0},

        // UI file substitution, UI movie events and sequence clip events:
        // located on retail by Oriol Gómez Sentís. Same function bodies as the
        // demo entry below, which documents them; only engine_free's
        // RIP-relative tail differs.
        // ui_file_add
        {0xBBFED0,
         "40 56 57 41 56 48 83 EC 30 48 C7 44 24 20 FE FF FF FF 48 89 5C 24 58 48 89 6C "
         "24 60 49 8B E9",
         0},
        // engine_alloc
        {0x5A45C0, "40 53 48 83 EC 40 85 D2 66 C7 44 24 30 01 00 B8 01 00 00 00", 0},
        // engine_free. The tail is the displacement of its engine_allocator load.
        {0x5A67C0,
         "40 53 48 83 EC 30 48 C7 44 24 20 FE FF FF FF 48 8B D9 48 8B 0D 97 E4 46 02",
         0},
        // engine_allocator (data global; RVA-only)
        {0x2A14C70, nullptr, 0},

        // ui_handler_call
        {0xBC8410,
         "48 89 5C 24 10 56 48 83 EC 20 48 8B 42 30 41 B9 00 00 00 00 44 8B 51 50", 0},
        // ui_movie_bridge_vtable (data; RVA-only)
        {0x1E8EA30, nullptr, 0},

        // Navmesh route query: not yet located on retail.
        {0, nullptr, 0},  // nav_ai_core_service
        {0, nullptr, 0},  // nav_project
        {0, nullptr, 0},  // nav_path_init
        {0, nullptr, 0},  // nav_path_solve
        {0, nullptr, 0},  // nav_observer_release

        // seq_event_feed
        {0x715CE0,
         "4C 8B DC 57 48 81 EC 90 00 00 00 49 C7 43 98 FE FF FF FF 49 89 5B 10 49 89 6B 18 "
         "49 89 73 20 49 8B E8 48 8B F1 8B 81 EC 01 00 00",
         0},

        // --- Phase 4 recon named anchors moved to tools/recon_named_anchors.cpp
        // (tool-only; not part of DBHook.dll). ---
    },
    {
        "99383373FEA7B8086375BC100E212DC66296FE2A6402125F4CEBDE2AF7198FCF",
        "DetroitBecomeHuman.exe Steam Demo 01.00 (ICE 8.0.4.Fix)",

        // frame_dispatcher. The demo .text is laid out in shifted zones; this
        // anchor sits in the +0x100 zone and reuses the retail signature.
        {0x5C41A0,
         "48 89 74 24 10 57 48 83 EC 20 33 F6 48 8B F9 89 31 8B 01 3D 90 00 00 00 "
         "0F 83 ?? ?? ?? ??",
         0},
        // frame_task_advance (same signature; the instruction bytes are
        // unchanged, only the containing function moved).
        {0x5C42AF, "83 43 0C FF 8B 43 0C 75 03 89 73 08 FF 07 8B 07 3D 90 00 00 00", 0x0C},

        // runtime_context (data global; RVA-only). The demo .data section base
        // is exactly 0x1000 below retail, so every data RVA shifts by -0x1000.
        {0x2A161E8, nullptr, 0},
        0x8,     // runtime_scheduler_field_offset
        0x0,     // scheduler_current_task_index  (dword index 0)
        0x1564,  // scheduler_frame_counter       (dword index)

        // luna_vm_manager (data global): *global is the manager object
        {0x2A13978, nullptr, 0},
        0x54,  // luna_vm_state_count_offset   (dword; live lua_State count)
        0x58,  // luna_vm_state_array_offset   (lua_State*[count])
        // gs_vm_service (data global)
        {0x2A13110, nullptr, 0},
        // gcp_script_event (data global)
        {0x2A13358, nullptr, 0},
        // gcp_script_event_registrar. Same function body as retail; the tail
        // carries the demo's RIP-relative displacement.
        {0x45E980,
         "48 8B C4 57 48 81 EC D0 00 00 00 48 C7 44 24 20 FE FF FF FF 48 89 58 18 33 DB "
         "89 58 08 48 8B 0D CC 52",
         0},
        // gcp_script_event_accessor. Same function body; demo displacement tail.
        {0x4340F0,
         "4C 8B DC 57 48 81 EC 80 00 00 00 49 C7 43 98 FE FF FF FF 49 89 5B 08 48 8B 05 "
         "4A F2",
         0},
        // cpp_call_handler
        {0x549F90, "48 8B D1 48 8B 0D ?? ?? ?? ?? 48 85 C9 0F 85 ?? ?? ?? ??", 0},
        // send_event
        {0x549D30,
         "40 55 56 57 41 56 41 57 48 8D 6C 24 C9 48 81 EC D0 00 00 00 48 C7 45 C7 FE "
         "FF FF FF 48 89 9C 24 10 01 00 00 48 8B F1 48",
         0},

        // --- Lua 5.1 C API (same signatures except lua_pushlstring's tail) ---
        // lua_tolstring(L, idx, len)
        {0x6B30E0,
         "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 20 "
         "49 8B F0 8B EA 48 8B F9",
         0},
        // lua_pushcclosure(L, fn, n)
        {0x6B3790,
         "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 20 48 8B EA 49 63 F8 "
         "48 8B D1 48 8B D9",
         0},
        // lua_load(L, reader, data, chunkname)
        {0x6B4850,
         "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 81 EC 80 "
         "00 00 00 4C 8B F2 48 8B E9 48 8B D1",
         0},
        // lua_pcall(L, nargs, nresults, errfunc)
        {0x6B4740,
         "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 40 "
         "44 8B F2 48 8B F9 48 8B D1 41 8B F1",
         0},

        // lua_pushlstring(L, s, len). Same body; demo RIP-relative tail.
        {0x6B3540,
         "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 20 48 8B EA 48 8B F9 "
         "48 8B D1 49 8B F0 48 8B 0D 11 04 36 02",
         0},

        // Native audio post wrapper (same body; optional anchor).
        {0x6AEDA0,
         "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 40 F3 0F 10 44 24 78 "
         "48",
         0},

        // SEQ_CHK chunk handler. The +0x100 zone shift keeps the relative call
        // displacements identical, so the retail signature still matches.
        {0x71BB10,
         "40 55 53 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 E1 48 81 EC A8 00 00 00 "
         "48 C7 45 CF FE FF FF FF 0F 29 B4 24 90 00 00 00 4C 8B EA 48 8B F9 48 81 C2 "
         "42 02 00 00 E8 65 CA E8 FF 49 8D 95 44 02 00 00 48 8B CF E8 86 C9 E8 FF 49 "
         "8D 95 C8 01 00 00 48 8B CF E8 27 18 01 00",
         0},

        // Ring-stream read primitive (same body; optional anchor).
        {0x5A8140,
         "45 85 C0 0F 84 D9 00 00 00 48 89 5C 24 18 48 89 6C 24 20 41 56 48 83 EC 20",
         0},

        // --- UI file substitution (optional; docs/hooks.md S7.3) -----------
        // ui_file_add FUN_140bbfff0(resource, name, size, data): called by all
        // six MENU_RES readers (v6 = FUN_140bbfb00); 31-byte unique prefix.
        {0xBBFFF0,
         "40 56 57 41 56 48 83 EC 30 48 C7 44 24 20 FE FF FF FF 48 89 5C 24 58 48 89 6C "
         "24 60 49 8B E9",
         0},
        // engine_alloc FUN_1405a46c0(allocator, size, tag): the readers' buffer
        // allocator; 20-byte unique prefix.
        {0x5A46C0, "40 53 48 83 EC 40 85 D2 66 C7 44 24 30 01 00 B8 01 00 00 00", 0},
        // engine_free FUN_1405a68c0(p): what the in-memory file's destructor
        // reaches (via FUN_140d5f288). Unique only with the demo displacement
        // of its allocator-global load, kept in the tail.
        {0x5A68C0,
         "40 53 48 83 EC 30 48 C7 44 24 20 FE FF FF FF 48 8B D9 48 8B 0D 97 D3 46 02",
         0},
        // engine_allocator DAT_142a13c70 (data global; RVA-only): *global is the
        // allocator object passed to engine_alloc.
        {0x2A13C70, nullptr, 0},

        // --- UI movie events (optional; docs/hooks.md S7.4) ----------------
        // ui_handler_call FUN_140bc8530(self, params): the movie bridge's
        // FunctionHandler::Call. Looks the record up by params->pUserData's
        // index, checks the argument count and types, then dispatches through
        // self's vtable +0x20. Referenced only from the two bridge vtables;
        // 24-byte unique prefix.
        {0xBC8530,
         "48 89 5C 24 10 56 48 83 EC 20 48 8B 42 30 41 B9 00 00 00 00 44 8B 51 50", 0},
        // ui_movie_bridge_vtable 0x141E8DF30 (data; RVA-only): installed by the
        // bridge constructor FUN_140bc16e0; +8 is Call, +0x10 the registration
        // FUN_140bc8ce0 that names QDF_SendEventImpl as record 0.
        {0x1E8DF30, nullptr, 0},

        // --- Navmesh route query (optional; docs/hooks.md S7.5) --------------
        // nav_ai_core_service DAT_142a1a210 (data; RVA-only): the singleton
        // FUN_1403c6f00 returns unchanged once created. Navmesh manager at +0x160,
        // its instance list at manager +0x1a0.
        {0x2A1A210, nullptr, 0},
        // nav_project FUN_140bfe000(instances, pos, result, 0): nearest polygon
        // over every instance, 0.5 m doubling to 8 m; registers result+0x30 with
        // the instance stored at result+0x60.
        {0xBFE000, "40 57 41 55 41 56 41 57 48 81 EC 98 00 00 00 48", 0},
        // nav_path_init FUN_140c03850(path+0x850): two projection results at
        // path+0x870 and path+0x8e0, observers at +0x8a0 and +0x910.
        {0xC03850, "48 83 EC 18 48 C7 04 24 FE FF FF FF 0F 57 C0 0F", 0},
        // nav_path_solve FUN_140bfa340(ctx, &status, path, profile, region):
        // snaps start and end, then straight line or polygon search; points at
        // path+0x20, count +0x820, status +0x950.
        {0xBFA340,
         "48 8B C4 48 89 58 08 48 89 50 10 55 56 57 41 54 41 55 41 56 41 57 48 8D 68 B1 48 81", 0},
        // nav_observer_release FUN_1401adfe0(observer): unregisters from its
        // subject and frees the observer's list.
        {0x1ADFE0,
         "40 53 48 83 EC 30 48 C7 44 24 20 FE FF FF FF 48 8B D9 48 8D 05 ?? ?? ?? ?? 48 89 01 48 8B 49 08",
         0},

        // --- Sequence clip events (optional; docs/hooks.md S7.6) -------------
        // seq_event_feed FUN_140715de0(twitch, handle, event): called by
        // StartMovie (call site 0x140824bd4, event "StartMovie") and StopMovie
        // (0x14082601d, "StopMovie") with movie + 0xD0 as the handle, and by the
        // action result reporter with other events. Returns at once unless
        // twitch +0x1EC is set. 43-byte unique prefix, through that gate test.
        {0x715DE0,
         "4C 8B DC 57 48 81 EC 90 00 00 00 49 C7 43 98 FE FF FF FF 49 89 5B 10 49 89 6B 18 "
         "49 89 73 20 49 8B E8 48 8B F1 8B 81 EC 01 00 00",
         0},
    },
};

// Does the signature `a.aob` match at `addr - a.aob_offset`?
bool VerifyAnchor(std::uintptr_t module_base, std::size_t module_size, const Anchor& a,
                  std::uintptr_t addr) {
  if (a.aob == nullptr) return true;  // nothing to verify against
  if (addr < a.aob_offset) return false;
  const std::uintptr_t match_start = addr - a.aob_offset;
  if (match_start < module_base) return false;

  BytePattern pat;
  if (!ParseBytePattern(a.aob, pat)) return false;

  const std::uintptr_t off = match_start - module_base;
  if (off + pat.size() > module_size) return false;

  const auto* p = reinterpret_cast<const std::uint8_t*>(match_start);
  for (std::size_t i = 0; i < pat.size(); ++i) {
    if (pat.mask[i] != 0 && p[i] != pat.bytes[i]) return false;
  }
  return true;
}

}  // namespace

const TargetVersion* FindTargetVersion(const char* sha256_hex) {
  if (sha256_hex == nullptr) return nullptr;
  for (const auto& t : kTargets) {
    if (EqualsIgnoreCase(t.sha256_hex, sha256_hex)) return &t;
  }
  return nullptr;
}

const TargetVersion* FindTargetVersionByAnchors(std::uintptr_t module_base,
                                                std::size_t module_size) {
  if (module_base == 0 || module_size == 0) return nullptr;
  const TargetVersion* found = nullptr;
  for (const auto& t : kTargets) {
    const Anchor* const anchors[] = {
        &t.frame_dispatcher, &t.frame_task_advance, &t.gcp_script_event_registrar,
        &t.gcp_script_event_accessor, &t.cpp_call_handler, &t.send_event,
        &t.lua_tolstring, &t.lua_pushcclosure, &t.lua_load, &t.lua_pcall,
        &t.lua_pushlstring, &t.audio_post, &t.seq_chunk_handler, &t.stream_read,
        &t.ui_file_add, &t.engine_alloc, &t.engine_free, &t.ui_handler_call,
        &t.nav_project, &t.nav_path_init, &t.nav_path_solve, &t.nav_observer_release,
        &t.seq_event_feed};
    std::size_t matched = 0;
    bool all = true;
    for (const Anchor* a : anchors) {
      if (!a->has_rva() || a->aob == nullptr) continue;  // not located for this build
      if (!VerifyAnchor(module_base, module_size, *a, module_base + a->rva)) {
        all = false;
        break;
      }
      ++matched;
    }
    if (!all || matched == 0) continue;
    if (found != nullptr) return nullptr;
    found = &t;
  }
  return found;
}

const TargetVersion* KnownTargetVersion() {
  return FindTargetVersion(kTargetExeSha256);
}

std::uintptr_t ResolveAnchor(std::uintptr_t module_base, std::size_t module_size,
                             const Anchor& a, bool* used_signature) {
  if (used_signature != nullptr) *used_signature = false;
  if (module_base == 0) return 0;

  if (a.has_rva()) {
    const std::uintptr_t candidate = module_base + a.rva;
    if (VerifyAnchor(module_base, module_size, a, candidate)) {
      return candidate;
    }
  }

  if (a.aob == nullptr) return 0;

  BytePattern pat;
  if (!ParseBytePattern(a.aob, pat)) return 0;
  // A full-image scan is only trusted when it is unambiguous: several of the
  // recovered signatures (e.g. the standard large-frame prologue) recur many
  // times, and hooking the wrong site would be worse than not hooking at all.
  // The RVA path above is the authoritative one for a known build.
  const auto hits = ScanModule(module_base, module_size, pat, 2);
  if (hits.size() != 1) return 0;
  if (used_signature != nullptr) *used_signature = true;
  return hits.front() + a.aob_offset;
}

}  // namespace dbhsdk
