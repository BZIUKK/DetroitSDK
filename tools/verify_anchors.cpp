// verify_anchors — offline validation of the version database (Phase 3/4).
//
// Maps the target executable as an image (no execution, no dependency loading),
// hashes it, selects the matching TargetVersion entry, and resolves every
// anchor through the *real* DBHSDK code path (ModuleImageSize + ParseBytePattern
// + VerifyAnchor / ScanModule). For each anchor it checks:
//
//   1. the RVA validates against the anchor's signature and resolves to
//      module_base + RVA (the authoritative, version-keyed path), and
//   2. whether the signature is image-unique: forcing the RVA to 0 must make
//      the signature scan land on exactly the same address (the fallback used
//      when a build drifts). A non-unique, missing or wrong signature is a
//      failure.
//
// The Phase 4 recon NamedAnchor table (the 40 engine C functions and the 43
// GAME_ENGINE_SERVICE methods; docs/script-model.md §3.5) is keyed to the
// default retail build. It is skipped for other entries because those anchors
// are tool-only and a build entry does not require them.
//
// Usage: verify_anchors <path-to-DetroitBecomeHuman.exe>
// Exit code 0 when every anchor resolves by RVA and every signature is unique.

#include <windows.h>

#include <cstdio>
#include <string>

#include "dbhsdk/aob.h"
#include "dbhsdk/sha256.h"
#include "dbhsdk/version.h"
#include "dbhsdk/version_db.h"

namespace {

int g_failures = 0;

std::wstring WidenPath(const char* path) {
  const int need = MultiByteToWideChar(CP_ACP, 0, path, -1, nullptr, 0);
  if (need <= 0) return std::wstring();
  std::wstring out(static_cast<std::size_t>(need), L'\0');
  if (MultiByteToWideChar(CP_ACP, 0, path, -1, out.data(), need) != need) {
    return std::wstring();
  }
  out.resize(static_cast<std::size_t>(need - 1));
  return out;
}

void Check(const char* name, const dbhsdk::Anchor& a, std::uintptr_t base, std::size_t size) {
  // An optional anchor with neither RVA nor signature has not been located for
  // this build (e.g. the UI-substitution anchors on retail). There is nothing
  // to verify; its feature simply stays unavailable there.
  if (!a.has_rva() && a.aob == nullptr) {
    std::printf("%-34s not located for this build (optional)\n", name);
    return;
  }
  bool by_sig = false;
  const std::uintptr_t addr = dbhsdk::ResolveAnchor(base, size, a, &by_sig);
  const std::uintptr_t want = base + a.rva;
  const bool rva_ok = (addr == want);
  if (!rva_ok) ++g_failures;

  // Data globals (null aob) carry no signature to prove; everything else must
  // re-locate uniquely with the RVA forced to 0.
  const bool has_sig = (a.aob != nullptr);
  std::string sig_status = "(data)";
  if (has_sig) {
    dbhsdk::BytePattern pat;
    if (!dbhsdk::ParseBytePattern(a.aob, pat)) {
      sig_status = "SIG-INVALID";
    } else {
      const auto hits = dbhsdk::ScanModule(base, size, pat, 2);
      if (hits.empty()) {
        sig_status = "SIG-MISSING";
      } else if (hits.size() > 1) {
        sig_status = "SIG-AMBIGUOUS";
      } else {
        const std::uintptr_t relocated = hits.front() + a.aob_offset;
        if (relocated == want) {
          sig_status = "sig-unique";
        } else {
          char buf[48];
          std::snprintf(buf, sizeof(buf), "SIG-MOVED@0x%llx",
                        static_cast<unsigned long long>(relocated));
          sig_status = buf;
        }
      }
    }
    if (sig_status != "sig-unique") ++g_failures;
  }

  std::printf("%-34s rva=0x%08X -> 0x%llx%s  %-8s %s\n", name, a.rva,
              static_cast<unsigned long long>(addr), by_sig ? " (sig)" : "",
              rva_ok ? "OK" : "MISMATCH", sig_status.c_str());
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: verify_anchors <exe>\n");
    return 2;
  }

  const std::wstring path = WidenPath(argv[1]);
  if (path.empty()) {
    std::printf("could not convert path: %s\n", argv[1]);
    return 1;
  }

  const std::string sha = dbhsdk::Sha256FileHex(path.c_str());
  if (sha.empty()) {
    std::printf("could not hash: %s\n", argv[1]);
    return 1;
  }
  std::printf("host sha256=%s\n", sha.c_str());

  const dbhsdk::TargetVersion* tv = dbhsdk::FindTargetVersion(sha.c_str());
  if (tv == nullptr) {
    std::printf("unknown target: no version-database entry for sha256=%s\n", sha.c_str());
    return 1;
  }
  std::printf("target: %s\n\n", tv->label);

  HMODULE h = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
  if (h == nullptr) {
    std::printf("LoadLibraryEx failed: %lu\n", GetLastError());
    return 1;
  }
  // A data-file handle has non-address bits set in the low bytes; the image is
  // 64 KiB-aligned.
  const auto base = reinterpret_cast<std::uintptr_t>(h) & ~static_cast<std::uintptr_t>(0xFFFF);
  const std::size_t size = dbhsdk::ModuleImageSize(base);
  std::printf("image base=0x%llx size=0x%zx\n", static_cast<unsigned long long>(base), size);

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
      {"ui_file_add", &tv->ui_file_add},
      {"engine_alloc", &tv->engine_alloc},
      {"engine_free", &tv->engine_free},
      {"ui_handler_call", &tv->ui_handler_call},
      {"nav_project", &tv->nav_project},
      {"nav_path_init", &tv->nav_path_init},
      {"nav_path_solve", &tv->nav_path_solve},
      {"nav_observer_release", &tv->nav_observer_release},
      {"seq_event_feed", &tv->seq_event_feed},
      {"runtime_context", &tv->runtime_context},
      {"luna_vm_manager", &tv->luna_vm_manager},
      {"gs_vm_service", &tv->gs_vm_service},
      {"gcp_script_event", &tv->gcp_script_event},
      {"engine_allocator", &tv->engine_allocator},
      {"ui_movie_bridge_vtable", &tv->ui_movie_bridge_vtable},
      {"nav_ai_core_service", &tv->nav_ai_core_service},
  };

  std::printf("named field anchors:\n");
  for (const Item& it : items) Check(it.name, *it.a, base, size);

  if (tv == dbhsdk::KnownTargetVersion()) {
    std::size_t named_count = 0;
    const dbhsdk::NamedAnchor* named = dbhsdk::ReconNamedAnchors(named_count);
    std::printf("\nrecon named anchors (%zu):\n", named_count);
    for (std::size_t i = 0; i < named_count; ++i) {
      const dbhsdk::NamedAnchor& na = named[i];
      Check(na.name, na.anchor, base, size);
    }
  } else {
    std::printf(
        "\nrecon named anchors: skipped (retail-only table; selected build is not the "
        "default)\n");
  }

  std::printf("\nfailures: %d\n", g_failures);
  FreeLibrary(h);
  return g_failures == 0 ? 0 : 1;
}
