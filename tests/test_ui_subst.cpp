#include <windows.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "check.h"
#include "dbh/plugin_api.h"
#include "guard.h"
#include "tests.h"
#include "ui_subst.h"

// UI file substitution with fake engine allocator functions: the filter table,
// first-wins ordering, replacement validation, and the ownership hand-over the
// engine's in-memory file wrapper depends on (new buffer from the engine
// allocator, original freed through the engine). No game process is involved.

namespace {

// --- Fake engine allocator --------------------------------------------------
int g_allocator_object = 0;
void* g_allocator_global = &g_allocator_object;
void* g_alloc_seen_allocator = nullptr;
std::uint32_t g_alloc_seen_size = 0;
int g_allocs = 0;
bool g_alloc_fails = false;
std::vector<void*> g_freed;

void* FakeAlloc(void* allocator, std::uint32_t size, const void*) {
  g_alloc_seen_allocator = allocator;
  g_alloc_seen_size = size;
  ++g_allocs;
  return g_alloc_fails ? nullptr : std::malloc(size);
}

void FakeFree(void* p) {
  g_freed.push_back(p);
  std::free(p);
}

// --- Filters -------------------------------------------------------------------
struct Seen {
  int calls = 0;
  std::string name;
  std::uint32_t size = 0;
  std::uint32_t struct_size = 0;
  std::string bytes;
};

int Observe(const DBH_UiFile* f, DBH_UiFileReplacement*, void* user) {
  Seen* s = static_cast<Seen*>(user);
  ++s->calls;
  s->name = f->name;
  s->size = f->size;
  s->struct_size = f->struct_size;
  s->bytes.assign(reinterpret_cast<const char*>(f->data), f->size);
  return 0;
}

const char kPatched[] = "GFX-patched-and-longer";

int ReplaceMovie(const DBH_UiFile* f, DBH_UiFileReplacement* out, void* user) {
  ++static_cast<Seen*>(user)->calls;
  if (std::strcmp(f->name, "MENU_OPTIONS_PC.gfx") != 0) return 0;
  out->data = kPatched;
  out->size = static_cast<std::uint32_t>(sizeof(kPatched) - 1);
  return 1;
}

std::uint32_t g_bad_size = 0;
const void* g_bad_data = nullptr;
int ReplaceInvalid(const DBH_UiFile*, DBH_UiFileReplacement* out, void* user) {
  ++static_cast<Seen*>(user)->calls;
  out->data = g_bad_data;
  out->size = g_bad_size;
  return 1;
}

#if defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
int FaultingFilter(const DBH_UiFile*, DBH_UiFileReplacement*, void*) {
  const std::uintptr_t zero = 0;
  *reinterpret_cast<volatile int*>(zero) = 1;
  return 0;
}

int g_detour_forwarded = 0;
void* FakeUiFileAdd(void* /*resource*/, const void* /*name*/, std::uint32_t /*size*/,
                    std::uint8_t* /*data*/) {
  ++g_detour_forwarded;
  return reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x1234));
}

struct FakeUiString {
  const char* chars;
};

// An engine-owned original buffer, as the reader would pass it.
std::uint8_t* Original(const char* text, std::uint32_t* size) {
  *size = static_cast<std::uint32_t>(std::strlen(text));
  auto* p = static_cast<std::uint8_t*>(std::malloc(*size));
  std::memcpy(p, text, *size);
  return p;
}

}  // namespace

void RunUiSubstTests() {
  using namespace dbh;
  using R = UiSubstResult;

  // Table rules: null and duplicate pairs rejected, removal of an unknown pair
  // reports 0, the same fn with another user is a distinct entry.
  Seen a, b;
  CHECK_EQ(UiSubstAddFilter(nullptr, &a), 0);
  CHECK_EQ(UiSubstAddFilter(&Observe, &a), 1);
  CHECK_EQ(UiSubstAddFilter(&Observe, &a), 0);
  CHECK_EQ(UiSubstAddFilter(&Observe, &b), 1);
  CHECK_EQ(UiSubstFilterCount(), std::size_t{2});
  CHECK_EQ(UiSubstRemoveFilter(&Observe, &b), 1);
  CHECK_EQ(UiSubstRemoveFilter(&Observe, &b), 0);
  CHECK_EQ(UiSubstFilterCount(), std::size_t{1});

  std::uint32_t size = 0;
  std::uint8_t* data = Original("GFX-original", &size);
  std::uint8_t* const original = data;

  // Unavailable (engine not configured / detour not installed): filters never run.
  CHECK(!UiSubstAvailable());
  CHECK(UiSubstOffer("MENU_OPTIONS_PC.gfx", &data, &size) == R::kUnchanged);
  CHECK_EQ(a.calls, 0);

  // A partially configured engine is still unavailable: each missing piece
  // alone decides it.
  UiSubstSetInstalled(true);
  const UiSubstEngine full{&FakeAlloc, &FakeFree, &g_allocator_global};
  UiSubstEngine engine = full;
  engine.alloc = nullptr;
  UiSubstConfigure(engine);
  CHECK(!UiSubstAvailable());
  engine = full;
  engine.free = nullptr;
  UiSubstConfigure(engine);
  CHECK(!UiSubstAvailable());
  engine = full;
  engine.allocator_global = nullptr;
  UiSubstConfigure(engine);
  CHECK(!UiSubstAvailable());
  UiSubstConfigure(full);
  CHECK(UiSubstAvailable());
  // Configured but not installed is unavailable too.
  UiSubstSetInstalled(false);
  CHECK(!UiSubstAvailable());
  UiSubstSetInstalled(true);

  // An observing filter sees the file and leaves it alone; nothing allocated.
  CHECK(UiSubstOffer("MENU_OPTIONS_PC.gfx", &data, &size) == R::kUnchanged);
  CHECK_EQ(a.calls, 1);
  CHECK(a.name == "MENU_OPTIONS_PC.gfx");
  CHECK_EQ(a.size, size);
  CHECK(a.bytes == "GFX-original");
  CHECK_EQ(a.struct_size, static_cast<std::uint32_t>(sizeof(DBH_UiFile)));
  CHECK(data == original);
  CHECK_EQ(g_allocs, 0);
  // A null engine name is offered as "".
  CHECK(UiSubstOffer(nullptr, &data, &size) == R::kUnchanged);
  CHECK(a.name.empty());

  // Replacement: copied into a new engine allocation of the new size, from the
  // allocator the global holds; the original freed through the engine.
  Seen r;
  CHECK_EQ(UiSubstAddFilter(&ReplaceMovie, &r), 1);
  const std::uint64_t replaced_before = UiSubstReplaceCount();
  CHECK(UiSubstOffer("MENU_OPTIONS_PC.gfx", &data, &size) == R::kReplaced);
  CHECK_EQ(g_allocs, 1);
  CHECK(g_alloc_seen_allocator == &g_allocator_object);
  CHECK_EQ(g_alloc_seen_size, static_cast<std::uint32_t>(sizeof(kPatched) - 1));
  CHECK_EQ(size, static_cast<std::uint32_t>(sizeof(kPatched) - 1));
  CHECK(data != original);
  CHECK(std::memcmp(data, kPatched, size) == 0);
  CHECK(g_freed.size() == 1 && g_freed[0] == original);
  CHECK_EQ(UiSubstReplaceCount(), replaced_before + 1);
  // Filters run in registration order: the observer before the replacer.
  CHECK_EQ(a.calls, 3);
  CHECK_EQ(r.calls, 1);

  // First replacement wins: a filter registered after it is not consulted.
  Seen later;
  CHECK_EQ(UiSubstAddFilter(&Observe, &later), 1);
  CHECK(UiSubstOffer("MENU_OPTIONS_PC.gfx", &data, &size) == R::kReplaced);
  CHECK_EQ(later.calls, 0);
  // Another file passes every filter and is left unchanged.
  std::uint8_t* const current = data;
  CHECK(UiSubstOffer("HostageScreen.dds", &data, &size) == R::kUnchanged);
  CHECK_EQ(later.calls, 1);
  CHECK(data == current);
  CHECK_EQ(UiSubstRemoveFilter(&Observe, &later), 1);
  CHECK_EQ(UiSubstRemoveFilter(&ReplaceMovie, &r), 1);

  // Invalid replacements are ignored (and the next filter consulted); each
  // case is one only that clause rejects.
  Seen bad;
  CHECK_EQ(UiSubstAddFilter(&ReplaceInvalid, &bad), 1);
  const int allocs_before = g_allocs;
  const std::size_t frees_before = g_freed.size();
  struct Case {
    const void* data;
    std::uint32_t size;
  } cases[] = {
      {nullptr, 4},                         // null data
      {kPatched, 0},                        // empty
      {kPatched, DBH_UI_FILE_MAX_SIZE + 1}, // over the cap
      {reinterpret_cast<const void*>(16), 4}, // non-null but unmapped pointer
      {kPatched, DBH_UI_FILE_MAX_SIZE},     // size not backed by a readable range
  };
  for (const Case& c : cases) {
    g_bad_data = c.data;
    g_bad_size = c.size;
    CHECK(UiSubstOffer("MENU_OPTIONS_PC.gfx", &data, &size) == R::kUnchanged);
  }
  CHECK_EQ(bad.calls, 5);
  CHECK_EQ(g_allocs, allocs_before);
  CHECK_EQ(g_freed.size(), frees_before);
  // A valid replacement whose engine allocation fails leaves the file alone.
  g_bad_data = kPatched;
  g_bad_size = static_cast<std::uint32_t>(sizeof(kPatched) - 1);
  g_alloc_fails = true;
  CHECK(UiSubstOffer("MENU_OPTIONS_PC.gfx", &data, &size) == R::kNoMemory);
  CHECK_EQ(g_allocs, allocs_before + 1);
  CHECK(data == current);  // allocation failure leaves the engine's buffer
  CHECK_EQ(g_freed.size(), frees_before);
  g_alloc_fails = false;
  CHECK_EQ(UiSubstRemoveFilter(&ReplaceInvalid, &bad), 1);

  // A missing allocator object (global still null) is not an allocation.
  CHECK_EQ(UiSubstAddFilter(&ReplaceMovie, &r), 1);
  g_allocator_global = nullptr;
  const int allocs_null = g_allocs;
  CHECK(UiSubstOffer("MENU_OPTIONS_PC.gfx", &data, &size) == R::kNoMemory);
  CHECK_EQ(g_allocs, allocs_null);
  CHECK(data == current);
  g_allocator_global = &g_allocator_object;
  CHECK_EQ(UiSubstRemoveFilter(&ReplaceMovie, &r), 1);

  // A faulting filter is abandoned under the guard; the file is unchanged.
  const bool guard_was_enabled = GuardEnabled();
  const bool guard = GuardInstall();
  CHECK(guard);
  if (guard) {
    GuardSetEnabled(true);
    CHECK_EQ(UiSubstAddFilter(&FaultingFilter, nullptr), 1);
    CHECK(UiSubstOffer("MENU_OPTIONS_PC.gfx", &data, &size) == R::kFaulted);
    CHECK(data == current);
    CHECK_EQ(UiSubstRemoveFilter(&FaultingFilter, nullptr), 1);
    GuardSetEnabled(guard_was_enabled);
  }

  // Table capacity.
  CHECK_EQ(UiSubstRemoveFilter(&Observe, &a), 1);
  std::vector<Seen> many(kUiSubstMaxFilters + 1);
  for (std::size_t i = 0; i < kUiSubstMaxFilters; ++i) {
    CHECK_EQ(UiSubstAddFilter(&Observe, &many[i]), 1);
  }
  CHECK_EQ(UiSubstAddFilter(&Observe, &many[kUiSubstMaxFilters]), 0);
  for (std::size_t i = 0; i < kUiSubstMaxFilters; ++i) {
    CHECK_EQ(UiSubstRemoveFilter(&Observe, &many[i]), 1);
  }
  CHECK_EQ(UiSubstFilterCount(), std::size_t{0});

  // An unreadable engine name is rejected before any filter or log formats it.
  Seen bad_name;
  CHECK_EQ(UiSubstAddFilter(&Observe, &bad_name), 1);
  CHECK(UiSubstOffer(reinterpret_cast<const char*>(static_cast<std::uintptr_t>(0x10)),
                     &data, &size) == R::kUnchanged);
  CHECK_EQ(bad_name.calls, 0);
  CHECK_EQ(UiSubstRemoveFilter(&Observe, &bad_name), 1);

  // Startup gate: the detour waits at most one shared timeout window. After the
  // first file times out, later files must not wait again; both are forwarded.
  CHECK(!UiSubstPluginsReady());
  SetEnvironmentVariableA("DBH_UI_SUBST_WAIT_MS", "1000");
  void** const trampoline = UiSubstTrampolineSlot();
  void* const saved_trampoline = *trampoline;
  *trampoline = reinterpret_cast<void*>(&FakeUiFileAdd);
  g_detour_forwarded = 0;
  FakeUiString file_name{"MENU_OPTIONS_PC.gfx"};
  using DetourFn = void* (*)(void*, const void*, std::uint32_t, std::uint8_t*);
  const auto detour = reinterpret_cast<DetourFn>(UiSubstDetour());
  const auto t0 = std::chrono::steady_clock::now();
  CHECK(detour(nullptr, &file_name, size, data) ==
        reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x1234)));
  const auto first_wait = std::chrono::steady_clock::now() - t0;
  CHECK(first_wait >= std::chrono::milliseconds(900));
  CHECK(first_wait < std::chrono::milliseconds(5000));
  CHECK_EQ(g_detour_forwarded, 1);
  CHECK(!UiSubstPluginsReady());
  const auto t1 = std::chrono::steady_clock::now();
  CHECK(detour(nullptr, &file_name, size, data) ==
        reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x1234)));
  const auto second_wait = std::chrono::steady_clock::now() - t1;
  CHECK(second_wait < std::chrono::milliseconds(500));
  CHECK_EQ(g_detour_forwarded, 2);
  *trampoline = saved_trampoline;
  SetEnvironmentVariableA("DBH_UI_SUBST_WAIT_MS", nullptr);

  // Startup gate: before plugins are marked ready a wait times out; another
  // thread marking them ready releases a waiter; afterwards it returns at once.
  CHECK(!UiSubstPluginsReady());
  CHECK(!UiSubstAwaitPlugins(20));
  {
    std::thread releaser([] {
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      UiSubstSetPluginsReady();
    });
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(UiSubstAwaitPlugins(kUiSubstStartupWaitMs));
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(kUiSubstStartupWaitMs));
    releaser.join();
  }
  CHECK(UiSubstPluginsReady());
  CHECK(UiSubstAwaitPlugins(0));

  // Teardown gate: shutdown makes the module unavailable, refuses new filters,
  // and drops offers before the plugin host runs shutdown callbacks.
  CHECK(UiSubstAvailable());
  UiSubstBeginShutdown();
  CHECK(!UiSubstAvailable());
  CHECK_EQ(UiSubstAddFilter(&Observe, &a), 0);
  CHECK(UiSubstOffer("MENU_OPTIONS_PC.gfx", &data, &size) == R::kUnchanged);
  CHECK_EQ(UiSubstFilterCount(), std::size_t{0});

  // Leave the module unavailable for any later test.
  UiSubstSetInstalled(false);
  UiSubstConfigure(UiSubstEngine{});
  std::free(data);
}
