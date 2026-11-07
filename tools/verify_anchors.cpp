// verify_anchors — offline validation of the version database (Phase 3/4).
//
// Maps the target executable as an image (no execution, no dependency loading)
// and resolves every anchor through the *real* DBHSDK code path
// (ModuleImageSize + ParseBytePattern + VerifyAnchor / ScanModule). For each
// anchor it checks:
//
//   1. the RVA validates against the anchor's signature and resolves to
//      module_base + RVA (the authoritative, version-keyed path), and
//   2. whether the signature is image-unique: forcing the RVA to 0 must make
//      the signature scan land on exactly the same address (the fallback used
//      when a build drifts). A non-unique or wrong signature is a failure.
//
// This covers both the named fields that drive hooks and the Phase 4 recon
// NamedAnchor table (the 40 engine C functions and the 43 GAME_ENGINE_SERVICE
// methods; docs/script-model.md §3.5).
//
// Usage: verify_anchors <path-to-DetroitBecomeHuman.exe>
// Exit code 0 when every anchor resolves by RVA and every signature is unique.

#include <windows.h>

#include <cstdio>

#include "dbhsdk/aob.h"
#include "dbhsdk/version.h"
#include "dbhsdk/version_db.h"

namespace {

int g_failures = 0;

void Check(const char* name, const dbhsdk::Anchor& a, std::uintptr_t base, std::size_t size) {
  bool by_sig = false;
  const std::uintptr_t addr = dbhsdk::ResolveAnchor(base, size, a, &by_sig);
  const std::uintptr_t want = base + a.rva;
  const bool rva_ok = (addr == want);
  if (!rva_ok) ++g_failures;

  // Data globals (null aob) carry no signature to prove; everything else must
  // re-locate uniquely with the RVA forced to 0.
  bool sig_ok = true;
  const bool has_sig = (a.aob != nullptr);
  if (has_sig) {
    dbhsdk::Anchor scan = a;
    scan.rva = 0;
    sig_ok = (dbhsdk::ResolveAnchor(base, size, scan, nullptr) == want);
    if (!sig_ok) ++g_failures;
  }

  std::printf("%-34s rva=0x%08X -> 0x%llx%s  %-8s %s\n", name, a.rva,
              static_cast<unsigned long long>(addr), by_sig ? " (sig)" : "",
              rva_ok ? "OK" : "MISMATCH",
              has_sig ? (sig_ok ? "sig-unique" : "SIG-NOT-UNIQUE") : "(data)");
}

}  // namespace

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
  };
  const Item items[] = {
      {"frame_dispatcher", &tv->frame_dispatcher},
      {"frame_task_advance", &tv->frame_task_advance},
      {"gcp_script_event_registrar", &tv->gcp_script_event_registrar},
      {"gcp_script_event_accessor", &tv->gcp_script_event_accessor},
      {"cpp_call_handler", &tv->cpp_call_handler},
      {"send_event", &tv->send_event},
      {"lua_tolstring", &tv->lua_tolstring},
      {"lua_pushcclosure", &tv->lua_pushcclosure},
      {"lua_load", &tv->lua_load},
      {"lua_pcall", &tv->lua_pcall},
      {"lua_pushlstring", &tv->lua_pushlstring},
      {"audio_post", &tv->audio_post},
      {"seq_chunk_handler", &tv->seq_chunk_handler},
      {"stream_read", &tv->stream_read},
      {"runtime_context", &tv->runtime_context},
      {"luna_vm_manager", &tv->luna_vm_manager},
      {"gs_vm_service", &tv->gs_vm_service},
      {"gcp_script_event", &tv->gcp_script_event},
  };

  std::printf("named field anchors:\n");
  for (const Item& it : items) Check(it.name, *it.a, base, size);

  std::size_t named_count = 0;
  const dbhsdk::NamedAnchor* named = dbhsdk::ReconNamedAnchors(named_count);
  std::printf("\nrecon named anchors (%zu):\n", named_count);
  for (std::size_t i = 0; i < named_count; ++i) {
    const dbhsdk::NamedAnchor& na = named[i];
    Check(na.name, na.anchor, base, size);
  }

  std::printf("\nfailures: %d\n", g_failures);
  FreeLibrary(h);
  return g_failures == 0 ? 0 : 1;
}
