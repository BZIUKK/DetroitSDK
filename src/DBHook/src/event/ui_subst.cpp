#include "ui_subst.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <string>

#include "config.h"
#include "guard.h"
#include "log.h"
#include "process_util.h"

namespace dbh {
namespace {

struct Filter {
  DBH_UiFileFilterFn fn;
  void* user;
};

std::mutex g_mutex;
Filter g_filters[kUiSubstMaxFilters];
std::size_t g_filter_count = 0;
// Lets the detour skip the lock entirely while no plugin has registered.
std::atomic<std::size_t> g_filter_count_relaxed{0};

UiSubstEngine g_engine;
std::atomic<bool> g_configured{false};
std::atomic<bool> g_installed{false};
std::atomic<bool> g_shutdown{false};

// In-flight offers. Shutdown drains this before the plugin host runs plugin
// shutdown callbacks, so a filter that already started completes safely.
std::mutex g_offer_mutex;
std::condition_variable g_offer_cv;
std::size_t g_active_offers = 0;

std::atomic<std::uint64_t> g_offers{0};
std::atomic<std::uint64_t> g_replaced{0};

void* g_trampoline = nullptr;

std::mutex g_ready_mutex;
std::condition_variable g_ready_cv;
std::atomic<bool> g_plugins_ready{false};
std::atomic<bool> g_wait_logged{false};
bool g_startup_deadline_set = false;
std::chrono::steady_clock::time_point g_startup_deadline;
std::atomic<bool> g_startup_window_closed{false};

// Long engine file names are truncated nowhere: a name that does not
// terminate within this bound is treated as invalid and the file is skipped.
constexpr std::size_t kMaxUiFileName = 4096;

struct FilterCall {
  Filter filter;
  const DBH_UiFile* file;
  DBH_UiFileReplacement* out;
  int rc;
};

void RunFilter(void* ctx) {
  auto* c = static_cast<FilterCall*>(ctx);
  c->rc = c->filter.fn(c->file, c->out, c->filter.user);
}

bool ValidReplacement(const DBH_UiFileReplacement& r) {
  return r.data != nullptr && r.size != 0 && r.size <= DBH_UI_FILE_MAX_SIZE &&
         FreshReadable(reinterpret_cast<std::uintptr_t>(r.data), r.size);
}

// Read the first field of the engine's String object and then the characters
// it points at, validating both. A null name object or null character pointer
// is the empty name, matching the engine.
bool ReadEngineFileName(const void* name, std::string* out) {
  out->clear();
  if (name == nullptr) return true;
  const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(name);
  if (!FreshReadable(addr, sizeof(std::uintptr_t))) return false;
  std::uintptr_t chars = 0;
  std::memcpy(&chars, name, sizeof(chars));
  if (chars == 0) return true;
  return SafeReadCString(chars, out, kMaxUiFileName);
}

bool AwaitStartupPlugins(std::uint32_t wait_ms) {
  std::unique_lock<std::mutex> lock(g_ready_mutex);
  if (g_plugins_ready.load(std::memory_order_acquire)) return true;
  if (g_shutdown.load(std::memory_order_acquire)) return false;
  if (!g_startup_deadline_set) {
    g_startup_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait_ms);
    g_startup_deadline_set = true;
  }
  g_ready_cv.wait_until(lock, g_startup_deadline, [] {
    return g_plugins_ready.load(std::memory_order_acquire) ||
           g_shutdown.load(std::memory_order_acquire);
  });
  return g_plugins_ready.load(std::memory_order_acquire);
}

struct OfferScope {
  bool entered;
  OfferScope() : entered(false) {
    std::lock_guard<std::mutex> lock(g_offer_mutex);
    if (!g_shutdown.load(std::memory_order_acquire)) {
      ++g_active_offers;
      entered = true;
    }
  }
  ~OfferScope() {
    if (!entered) return;
    {
      std::lock_guard<std::mutex> lock(g_offer_mutex);
      --g_active_offers;
    }
    g_offer_cv.notify_all();
  }
};

using UiFileAddFn = void* (*)(void* resource, const void* name, std::uint32_t size,
                              std::uint8_t* data);

// ui_file_add(resource, const String* name, u32 size, u8* data). The engine
// string's first field is its character pointer (null for an empty string).
// The callers ignore the return value; it is forwarded unchanged regardless.
void* DetourUiFileAdd(void* resource, const void* name, std::uint32_t size,
                                 std::uint8_t* data) {
  if (!g_plugins_ready.load(std::memory_order_acquire) &&
      !g_startup_window_closed.load(std::memory_order_acquire) &&
      !g_shutdown.load(std::memory_order_acquire) && UiSubstAvailable() &&
      data != nullptr && name != nullptr) {
    // Startup-only: read once. The default covers a cold-cache hash; a very
    // slow disk can raise it without recompiling.
    static const std::uint32_t wait_ms = static_cast<std::uint32_t>(ConfigGetInt(
        "ui_subst_wait_ms", "DBH_UI_SUBST_WAIT_MS", kUiSubstStartupWaitMs, 1000, 120000));
    const auto start = std::chrono::steady_clock::now();
    const bool ready = AwaitStartupPlugins(wait_ms);
    g_startup_window_closed.store(true, std::memory_order_release);
    if (!g_wait_logged.exchange(true)) {
      const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now() - start)
                               .count();
      if (ready) {
        LogInfo("ui_subst: held a startup file %lld ms until plugins loaded.", ms);
      } else if (!g_shutdown.load(std::memory_order_acquire)) {
        LogWarn("ui_subst: plugins still loading after %lld ms; startup files go on unfiltered.",
                ms);
      }
    }
  }
  if (!g_shutdown.load(std::memory_order_acquire) &&
      g_filter_count_relaxed.load(std::memory_order_acquire) != 0 && UiSubstAvailable() &&
      data != nullptr && name != nullptr) {
    std::string file_name;
    if (ReadEngineFileName(name, &file_name)) {
      UiSubstOffer(file_name.c_str(), &data, &size);
    }
  }
  if (g_trampoline == nullptr) {
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true)) {
      LogError("ui_subst: trampoline missing; forwarding calls unchanged is impossible.");
    }
    return nullptr;
  }
  return reinterpret_cast<UiFileAddFn>(g_trampoline)(resource, name, size, data);
}

}  // namespace

void UiSubstSetPluginsReady() {
  {
    std::lock_guard<std::mutex> lock(g_ready_mutex);
    g_plugins_ready.store(true, std::memory_order_release);
  }
  g_ready_cv.notify_all();
}

bool UiSubstPluginsReady() { return g_plugins_ready.load(std::memory_order_acquire); }

bool UiSubstAwaitPlugins(std::uint32_t timeout_ms) {
  std::unique_lock<std::mutex> lock(g_ready_mutex);
  g_ready_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [] {
    return g_plugins_ready.load(std::memory_order_acquire) ||
           g_shutdown.load(std::memory_order_acquire);
  });
  return g_plugins_ready.load(std::memory_order_acquire);
}

void UiSubstBeginShutdown() {
  {
    std::lock_guard<std::mutex> lock(g_ready_mutex);
    g_shutdown.store(true, std::memory_order_release);
    g_startup_window_closed.store(true, std::memory_order_release);
  }
  g_ready_cv.notify_all();
  {
    std::unique_lock<std::mutex> lock(g_offer_mutex);
    g_offer_cv.wait(lock, [] { return g_active_offers == 0; });
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_filter_count = 0;
    g_filter_count_relaxed.store(0, std::memory_order_release);
    for (auto& f : g_filters) f = Filter{nullptr, nullptr};
  }
  g_installed.store(false, std::memory_order_release);
}

bool UiSubstEnabled() { return ConfigGetBool("ui_subst", "DBH_UI_SUBST", true); }

void UiSubstConfigure(const UiSubstEngine& engine) {
  g_engine = engine;
  g_configured.store(engine.alloc != nullptr && engine.free != nullptr &&
                         engine.allocator_global != nullptr,
                     std::memory_order_release);
}

void UiSubstSetInstalled(bool installed) {
  g_installed.store(installed, std::memory_order_release);
}

bool UiSubstAvailable() {
  return !g_shutdown.load(std::memory_order_acquire) &&
         g_configured.load(std::memory_order_acquire) &&
         g_installed.load(std::memory_order_acquire);
}

int UiSubstAddFilter(DBH_UiFileFilterFn fn, void* user) {
  if (fn == nullptr) return 0;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_shutdown.load(std::memory_order_acquire)) return 0;
  if (g_filter_count == kUiSubstMaxFilters) return 0;
  for (std::size_t i = 0; i < g_filter_count; ++i) {
    if (g_filters[i].fn == fn && g_filters[i].user == user) return 0;
  }
  g_filters[g_filter_count++] = Filter{fn, user};
  g_filter_count_relaxed.store(g_filter_count, std::memory_order_release);
  return 1;
}

int UiSubstRemoveFilter(DBH_UiFileFilterFn fn, void* user) {
  std::lock_guard<std::mutex> lock(g_mutex);
  for (std::size_t i = 0; i < g_filter_count; ++i) {
    if (g_filters[i].fn == fn && g_filters[i].user == user) {
      // Keep registration order: later filters move up one slot.
      for (std::size_t j = i + 1; j < g_filter_count; ++j) g_filters[j - 1] = g_filters[j];
      --g_filter_count;
      g_filter_count_relaxed.store(g_filter_count, std::memory_order_release);
      return 1;
    }
  }
  return 0;
}

std::size_t UiSubstFilterCount() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_filter_count;
}

UiSubstResult UiSubstOffer(const char* name, std::uint8_t** data, std::uint32_t* size) {
  if (data == nullptr || *data == nullptr || size == nullptr || !UiSubstAvailable()) {
    return UiSubstResult::kUnchanged;
  }
  OfferScope offer;
  if (!offer.entered) return UiSubstResult::kUnchanged;

  // Copy the engine name into a validated local buffer before any callback or
  // log touches it; a bogus engine string must not fault in libc formatting.
  std::string file_name_storage;
  if (name != nullptr &&
      !SafeReadCString(reinterpret_cast<std::uintptr_t>(name), &file_name_storage,
                       kMaxUiFileName)) {
    LogWarn("ui_subst: unreadable engine file name; file left unchanged.");
    return UiSubstResult::kUnchanged;
  }
  const char* file_name = file_name_storage.c_str();

  // Snapshot under the lock, call without it: a filter may (un)register.
  Filter filters[kUiSubstMaxFilters];
  std::size_t count = 0;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    count = g_filter_count;
    for (std::size_t i = 0; i < count; ++i) filters[i] = g_filters[i];
  }
  if (count == 0) return UiSubstResult::kUnchanged;
  g_offers.fetch_add(1, std::memory_order_relaxed);

  DBH_UiFile file{};
  file.struct_size = static_cast<std::uint32_t>(sizeof(DBH_UiFile));
  file.size = *size;
  file.name = file_name;
  file.data = *data;

  DBH_UiFileReplacement chosen{};
  bool have = false;
  for (std::size_t i = 0; i < count && !have; ++i) {
    DBH_UiFileReplacement out{};
    FilterCall call{filters[i], &file, &out, 0};
    if (!GuardRun(&RunFilter, &call)) {
      LogWarn("ui_subst: a filter faulted on \"%s\"; file left unchanged.", file_name);
      return UiSubstResult::kFaulted;
    }
    if (call.rc != 1) continue;
    if (!ValidReplacement(out)) {
      LogWarn("ui_subst: filter %zu returned an invalid replacement for \"%s\" (size %u); "
              "ignored.",
              i, file_name, out.size);
      continue;
    }
    chosen = out;
    have = true;
  }
  if (!have) return UiSubstResult::kUnchanged;
  if (!FreshReadable(reinterpret_cast<std::uintptr_t>(chosen.data), chosen.size)) {
    LogWarn("ui_subst: replacement for \"%s\" is no longer readable; file left unchanged.",
            file_name);
    return UiSubstResult::kUnchanged;
  }

  // The engine wrapper frees the buffer it is given through engine_free, so the
  // replacement must come from the same allocator the readers use.
  void* allocator = (g_engine.allocator_global != nullptr) ? *g_engine.allocator_global : nullptr;
  void* copy = (allocator != nullptr) ? g_engine.alloc(allocator, chosen.size, nullptr) : nullptr;
  if (copy == nullptr) {
    LogWarn("ui_subst: engine allocation of %u bytes for \"%s\" failed; file left unchanged.",
            chosen.size, file_name);
    return UiSubstResult::kNoMemory;
  }
  std::memcpy(copy, chosen.data, chosen.size);
  const std::uint32_t old_size = *size;
  g_engine.free(*data);
  *data = static_cast<std::uint8_t*>(copy);
  *size = chosen.size;
  g_replaced.fetch_add(1, std::memory_order_relaxed);
  LogInfo("ui_subst: \"%s\" %u -> %u bytes", file_name, old_size, chosen.size);
  return UiSubstResult::kReplaced;
}

std::uint64_t UiSubstOfferCount() { return g_offers.load(std::memory_order_relaxed); }
std::uint64_t UiSubstReplaceCount() { return g_replaced.load(std::memory_order_relaxed); }

void* UiSubstDetour() { return reinterpret_cast<void*>(&DetourUiFileAdd); }
void** UiSubstTrampolineSlot() { return &g_trampoline; }

}  // namespace dbh
