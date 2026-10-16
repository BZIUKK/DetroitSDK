// verify_anchors — offline validation of the version database (Phase 3).
//
// Maps the target executable as an image (no execution, no dependency loading)
// and resolves every anchor through the *real* DBHSDK code path
// (ModuleImageSize + ParseBytePattern + VerifyAnchor / ScanModule). Two things
// are checked:
//
//   1. every anchor's RVA validates against its signature and resolves to
//      module_base + RVA (the authoritative, version-keyed path), and
//   2. the signature-only fallback (used when a build drifts) either finds the
//      exact same address (unique signature) or refuses an ambiguous one.
//
// Usage: verify_anchors <path-to-DetroitBecomeHuman.exe>
// Exit code 0 when every anchor resolves by RVA.

#include <windows.h>

#include <cstdio>

#include "dbhsdk/aob.h"
#include "dbhsdk/version.h"
#include "dbhsdk/version_db.h"

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: verify_anchors <exe>\n");
    return 2;
  }

  HMODULE h = LoadLibraryExA(argv[1], nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
  if (h == nullptr) {
    std::printf("LoadLibraryEx failed: %lu\n", GetLastError());
    return 1;
  }
  // A data-file handle has non-address bits set in the low bytes; the image is
  // 64 KiB-aligned.
  const auto base = reinterpret_cast<std::uintptr_t>(h) & ~static_cast<std::uintptr_t>(0xFFFF);
  const std::size_t size = dbhsdk::ModuleImageSize(base);
  std::printf("image base=0x%llx size=0x%zx\n", static_cast<unsigned long long>(base), size);

  const dbhsdk::TargetVersion* tv = dbhsdk::KnownTargetVersion();
  if (tv == nullptr) {
    std::printf("no known target version in the database\n");
    return 1;
  }
  std::printf("target: %s\n\n", tv->label);

  struct Item {
    const char* name;
    const dbhsdk::Anchor* a;
    bool data;  // data globals have no signature; RVA-only
  };
  const Item items[] = {
      {"frame_dispatcher", &tv->frame_dispatcher, false},
      {"frame_task_advance", &tv->frame_task_advance, false},
      {"gcp_script_event_registrar", &tv->gcp_script_event_registrar, false},
      {"gcp_script_event_accessor", &tv->gcp_script_event_accessor, false},
      {"cpp_call_handler", &tv->cpp_call_handler, false},
      {"send_event", &tv->send_event, false},
      {"lua_tolstring", &tv->lua_tolstring, false},
      {"lua_pushcclosure", &tv->lua_pushcclosure, false},
      {"luaL_loadbuffer", &tv->luaL_loadbuffer, false},
      {"lua_pcall", &tv->lua_pcall, false},
      {"runtime_context", &tv->runtime_context, true},
      {"luna_vm_manager", &tv->luna_vm_manager, true},
      {"gs_vm_service", &tv->gs_vm_service, true},
      {"gcp_script_event", &tv->gcp_script_event, true},
  };

  int failures = 0;
  for (const Item& it : items) {
    bool by_sig = false;
    const std::uintptr_t addr = dbhsdk::ResolveAnchor(base, size, *it.a, &by_sig);
    const std::uintptr_t want = base + it.a->rva;
    const bool ok = (addr == want);
    if (!ok) ++failures;
    std::printf("%-28s rva=0x%08X -> 0x%llx%s  %s\n", it.name, it.a->rva,
                static_cast<unsigned long long>(addr), by_sig ? " (sig)" : "",
                ok ? "OK" : "MISMATCH");
  }

  std::printf("\nsignature-only fallback (RVA forced to 0):\n");
  for (const Item& it : items) {
    if (it.a->aob == nullptr) continue;
    dbhsdk::Anchor scan = *it.a;
    scan.rva = 0;
    const std::uintptr_t addr = dbhsdk::ResolveAnchor(base, size, scan, nullptr);
    const bool eq = (addr == base + it.a->rva);
    std::printf("  %-28s %s\n", it.name,
                eq ? "unique (matches RVA)"
                   : (addr == 0 ? "ambiguous (refused, by design)" : "WRONG ADDRESS"));
  }

  std::printf("\nfailures: %d\n", failures);
  FreeLibrary(h);
  return failures == 0 ? 0 : 1;
}
