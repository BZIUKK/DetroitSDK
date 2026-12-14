#include <windows.h>

#include <cstdint>
#include <cstring>

#include "check.h"
#include "dbhsdk/aob.h"
#include "dbhsdk/version.h"
#include "dbhsdk/version_db.h"
#include "tests.h"

namespace {

// Write an anchor's signature where a build with that entry would carry it.
void Plant(std::uint8_t* image, const dbhsdk::Anchor& a) {
  dbhsdk::BytePattern pat;
  if (!a.has_rva() || a.aob == nullptr || !dbhsdk::ParseBytePattern(a.aob, pat)) return;
  std::memcpy(image + a.rva - a.aob_offset, pat.bytes.data(), pat.size());
}

void PlantAll(std::uint8_t* image, const dbhsdk::TargetVersion& t) {
  for (const dbhsdk::Anchor* a :
       {&t.frame_dispatcher, &t.frame_task_advance, &t.gcp_script_event_registrar,
        &t.gcp_script_event_accessor, &t.cpp_call_handler, &t.send_event, &t.lua_tolstring,
        &t.lua_pushcclosure, &t.lua_load, &t.lua_pcall, &t.lua_pushlstring, &t.audio_post,
        &t.seq_chunk_handler, &t.stream_read, &t.ui_file_add, &t.engine_alloc, &t.engine_free,
        &t.ui_handler_call, &t.nav_project, &t.nav_path_init, &t.nav_path_solve,
        &t.nav_observer_release, &t.seq_event_feed}) {
    Plant(image, *a);
  }
}

// Recognising a build from its mapped image, before the file is hashed.
void RunAnchorMatchTests(const dbhsdk::TargetVersion* retail, const dbhsdk::TargetVersion* demo) {
  using dbhsdk::FindTargetVersionByAnchors;
  constexpr std::size_t kSize = 0x1000000;  // past the highest code anchor
  for (const dbhsdk::TargetVersion* t : {retail, demo}) {
    auto* image = static_cast<std::uint8_t*>(
        VirtualAlloc(nullptr, kSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    CHECK(image != nullptr);
    if (image == nullptr) return;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    CHECK(FindTargetVersionByAnchors(base, kSize) == nullptr);
    PlantAll(image, *t);
    CHECK(FindTargetVersionByAnchors(base, kSize) == t);
    // One wrong byte in any one signature is another build.
    image[t->send_event.rva] ^= 0xFF;
    CHECK(FindTargetVersionByAnchors(base, kSize) == nullptr);
    image[t->send_event.rva] ^= 0xFF;
    image[t->stream_read.rva] ^= 0xFF;
    CHECK(FindTargetVersionByAnchors(base, kSize) == nullptr);
    image[t->stream_read.rva] ^= 0xFF;
    CHECK(FindTargetVersionByAnchors(base, kSize) == t);
    // Anchors past the end of the image are not read.
    CHECK(FindTargetVersionByAnchors(base, t->stream_read.rva) == nullptr);
    CHECK(FindTargetVersionByAnchors(base, 0) == nullptr);
    VirtualFree(image, 0, MEM_RELEASE);
  }
  CHECK(FindTargetVersionByAnchors(0, kSize) == nullptr);
}

}  // namespace

void RunVersionDbTests() {
  using namespace dbhsdk;

  const TargetVersion* known = KnownTargetVersion();
  CHECK(known != nullptr);
  if (known != nullptr) {
    CHECK(known->label != nullptr && known->label[0] != '\0');
    CHECK(known->sha256_hex != nullptr);
    CHECK_EQ(std::strlen(known->sha256_hex), std::size_t{64});
    // Lookup by the primary key must return the same entry.
    CHECK(FindTargetVersion(known->sha256_hex) == known);
  }

  constexpr const char* kDemoSha256 =
      "99383373FEA7B8086375BC100E212DC66296FE2A6402125F4CEBDE2AF7198FCF";
  const TargetVersion* demo = FindTargetVersion(kDemoSha256);
  CHECK(demo != nullptr);
  if (demo != nullptr) {
    // The demo is a second, distinct entry; the default target stays retail.
    CHECK(demo != known);
    CHECK(demo->label != nullptr && demo->label[0] != '\0');
    CHECK(demo->sha256_hex != nullptr);
    CHECK_EQ(std::strlen(demo->sha256_hex), std::size_t{64});
    // Lookup is case-insensitive.
    CHECK(FindTargetVersion(
              "99383373fea7b8086375bc100e212dc66296fe2a6402125f4cebde2af7198fcf") == demo);
  }

  CHECK(FindTargetVersion(nullptr) == nullptr);
  CHECK(FindTargetVersion("0000000000000000000000000000000000000000000000000000000000000000") ==
        nullptr);

  if (known != nullptr && demo != nullptr) RunAnchorMatchTests(known, demo);
}
