#include "bigfile_trace.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "config.h"
#include "hook_engine.h"
#include "hooks.h"
#include "log.h"
#include "process_util.h"

// BigFile load-path probe (see bigfile_trace.h).
//
// Run #1 taught us that the engine does NOT stream BigFile resources through
// the loose-file reader at RVA 0x5A8040 (that only ever saw JSON/config files),
// and that the id/lookup sites were unrelated. So this probe stops guessing at
// engine internals and watches the *operating system* boundary instead: the
// chunk files (BigFile_PC.dat / .dNN) and any extra *.idx archives are only
// reachable through Win32 file APIs and file mappings. Logging those answers,
// with certainty:
//   - whether the engine scans for additional .idx archives (a "local patch"
//     folder) and where;
//   - which chunk file backs a resource, and at what offset/size it is read or
//     mapped.
// Both facts decide the DBH_BIGFILE_SUBST strategy (hook the loader vs. drop a
// side-car archive).
//
// Nothing here changes behaviour: every detour forwards and only logs, with a
// hard line cap and a name filter, so the log stays small and hot paths cheap.

namespace dbh {
namespace {

// Loose-file reader/stream constructor (named files only). Cheap, and it names
// the config/profile files the engine opens.
constexpr std::uintptr_t kRvaStreamCtor = 0x5A86B0;

constexpr std::size_t kHandleSlots = 1024;
constexpr std::size_t kNameCap = 120;

constexpr std::uint64_t kCapOpen = 2000;
constexpr std::uint64_t kCapFind = 400;
constexpr std::uint64_t kCapIo = 2000;
constexpr std::uint64_t kCapCtor = 100;

std::atomic<bool> g_enabled{false};
std::atomic<std::uint64_t> g_open_lines{0};
std::atomic<std::uint64_t> g_find_lines{0};
std::atomic<std::uint64_t> g_io_lines{0};
std::atomic<std::uint64_t> g_view_lines{0};
std::atomic<std::uint64_t> g_ctor_lines{0};

// Per-site budget: a hot site that loves to enumerate (FindFirstFile) can only
// burn its own share, so the file-open/read lines we actually care about are
// never starved out of the log.
bool WantLog(std::atomic<std::uint64_t>& counter, std::uint64_t cap) {
  if (!g_enabled.load(std::memory_order_relaxed)) return false;
  const std::uint64_t v = counter.fetch_add(1, std::memory_order_relaxed);
  if (v >= cap) {
    counter.fetch_sub(1, std::memory_order_relaxed);
    return false;
  }
  return true;
}

// --- handle -> path table (open addressing, lock-free, benign races) --------
struct HandleEntry {
  HANDLE h;
  char name[kNameCap];
};
HandleEntry g_handles[kHandleSlots];

unsigned HandleSlot(HANDLE h) {
  const std::uintptr_t v = reinterpret_cast<std::uintptr_t>(h);
  return static_cast<unsigned>(((v >> 4) * 2654435761u) >> 21) & (kHandleSlots - 1);
}

void TrackHandle(HANDLE h, const char* name) {
  if (h == nullptr || h == INVALID_HANDLE_VALUE || name == nullptr) return;
  const unsigned base = HandleSlot(h);
  for (unsigned k = 0; k < 8; ++k) {
    HandleEntry& e = g_handles[(base + k) & (kHandleSlots - 1)];
    if (e.h == h || e.h == nullptr) {
      e.h = h;
      std::snprintf(e.name, kNameCap, "%s", name);
      return;
    }
  }
}

const char* NameOfHandle(HANDLE h) {
  if (h == nullptr) return nullptr;
  const unsigned base = HandleSlot(h);
  for (unsigned k = 0; k < 8; ++k) {
    const HandleEntry& e = g_handles[(base + k) & (kHandleSlots - 1)];
    if (e.h == h) return e.name;
    if (e.h == nullptr) return nullptr;
  }
  return nullptr;
}

// Case-insensitive substring test (ASCII paths only).
bool HasCI(const char* hay, const char* needle) {
  if (hay == nullptr || needle == nullptr) return false;
  const std::size_t nl = std::strlen(needle);
  if (nl == 0) return true;
  for (const char* p = hay; *p != '\0'; ++p) {
    std::size_t i = 0;
    while (i < nl && p[i] != '\0') {
      char a = p[i];
      char b = needle[i];
      if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
      if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
      if (a != b) break;
      ++i;
    }
    if (i == nl) return true;
  }
  return false;
}

// Only paths that can matter for the archive/override question.
bool Interesting(const char* name) {
  if (name == nullptr || name[0] == '\0') return false;
  return HasCI(name, "bigfile") || HasCI(name, ".idx") || HasCI(name, ".dep") ||
         HasCI(name, ".dbg") || HasCI(name, "patch");
}

// DBHook's own mod/plugin hot-reload polling and its own config/log files are
// not interesting, and at ~2 Hz per mod the polling would otherwise consume the
// whole find budget.
bool OwnNoise(const char* name) {
  if (name == nullptr) return false;
  return HasCI(name, "\\mods\\") || HasCI(name, "/mods/") || HasCI(name, "\\plugins\\") ||
         HasCI(name, "/plugins/") || HasCI(name, "dbhook");
}

// Windows/driver noise: HID device opens and INF/PNF property reads that the
// controller libraries trigger on every enumeration. Irrelevant here, and they
// would otherwise consume the whole open budget (run #4: ~1900 of 2000 opens).
bool SystemNoise(const char* name) {
  if (name == nullptr || name[0] == '\0') return false;
  return HasCI(name, "hid#vid") || HasCI(name, "\\\\?\\") || HasCI(name, "\\.\\") ||
         HasCI(name, "\\windows\\inf") || HasCI(name, ".pnf");
}

// Case-insensitive equality (ASCII module/function names).
bool EqualCI(const char* a, const char* b) {
  if (a == nullptr || b == nullptr) return false;
  while (*a != '\0' && *b != '\0') {
    char x = *a++;
    char y = *b++;
    if (x >= 'A' && x <= 'Z') x = static_cast<char>(x - 'A' + 'a');
    if (y >= 'A' && y <= 'Z') y = static_cast<char>(y - 'A' + 'a');
    if (x != y) return false;
  }
  return *a == '\0' && *b == '\0';
}

// Return the address the *game* actually calls for (module, function), read
// straight out of the main module's import table.
//
// This matters: the exe imports CreateFileW/ReadFile/... from KERNEL32.dll, but
// on Windows those are forwarded exports and the loader binds the IAT entry to
// the real implementation in KernelBase.dll. Hooking the kernel32 stub address
// (as the first probe did) therefore never fires for the game's own calls.
void* IatResolve(std::uintptr_t base, const char* module, const char* func) {
  if (base == 0 || module == nullptr || func == nullptr) return nullptr;
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;
  const IMAGE_DATA_DIRECTORY& dir =
      nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (dir.VirtualAddress == 0) return nullptr;

  const auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
  for (; desc->Name != 0; ++desc) {
    const char* dll = reinterpret_cast<const char*>(base + desc->Name);
    if (!EqualCI(dll, module)) continue;
    const auto* oft = reinterpret_cast<const IMAGE_THUNK_DATA*>(
        base + (desc->OriginalFirstThunk != 0 ? desc->OriginalFirstThunk : desc->FirstThunk));
    const auto* ft = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + desc->FirstThunk);
    for (std::size_t i = 0; oft[i].u1.AddressOfData != 0; ++i) {
      if ((oft[i].u1.Ordinal & 0x8000000000000000ULL) != 0) continue;  // import by ordinal
      const auto* byname = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + oft[i].u1.AddressOfData);
      if (!EqualCI(reinterpret_cast<const char*>(byname->Name), func)) continue;
      return reinterpret_cast<void*>(static_cast<std::uintptr_t>(ft[i].u1.Function));
    }
  }
  return nullptr;
}

void WideToNarrow(const wchar_t* w, char* out, std::size_t cap) {
  out[0] = '\0';
  if (w == nullptr || cap < 2) return;
  const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, static_cast<int>(cap), nullptr, nullptr);
  if (n <= 0) out[cap - 1] = '\0';
}

// --- function pointer types -------------------------------------------------
using StreamCtorFn = void* (*)(void*, const char*, unsigned, void*, void*, void*, unsigned);
using CreateFileWFn =
    HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using CreateFileAFn =
    HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using FindFirstFileWFn = HANDLE(WINAPI*)(LPCWSTR, LPWIN32_FIND_DATAW);
using FindFirstFileAFn = HANDLE(WINAPI*)(LPCSTR, LPWIN32_FIND_DATAA);
using SetFilePointerExFn = BOOL(WINAPI*)(HANDLE, LARGE_INTEGER, PLARGE_INTEGER, DWORD);
using ReadFileFn = BOOL(WINAPI*)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
using CreateFileMappingWFn =
    HANDLE(WINAPI*)(HANDLE, LPSECURITY_ATTRIBUTES, DWORD, DWORD, DWORD, LPCWSTR);
using MapViewOfFileFn = LPVOID(WINAPI*)(HANDLE, DWORD, DWORD, DWORD, SIZE_T);
using MapViewOfFileExFn = LPVOID(WINAPI*)(HANDLE, DWORD, DWORD, DWORD, SIZE_T, LPVOID);
using NtCreateSectionFn = long(NTAPI*)(PHANDLE, ULONG, PVOID, PLARGE_INTEGER, ULONG, ULONG, HANDLE);
using NtMapViewOfSectionFn = long(NTAPI*)(HANDLE, HANDLE, PVOID*, ULONG_PTR, SIZE_T,
                                          PLARGE_INTEGER, PSIZE_T, ULONG, ULONG, ULONG);

void* g_ctor_tramp = nullptr;
void* g_createfilew_tramp = nullptr;
void* g_createfilea_tramp = nullptr;
void* g_findfirstw_tramp = nullptr;
void* g_findfirsta_tramp = nullptr;
void* g_setfpex_tramp = nullptr;
void* g_readfile_tramp = nullptr;
void* g_mappingw_tramp = nullptr;
void* g_mapview_tramp = nullptr;
void* g_mapviewex_tramp = nullptr;
void* g_ntcreatesection_tramp = nullptr;
void* g_ntmapview_tramp = nullptr;

// Re-entrancy depth per site. Kept so a hook installed on both a forwarder stub
// and the real implementation (should that ever happen) logs only once.
thread_local int g_depth_createfilew = 0;
thread_local int g_depth_createfilea = 0;
thread_local int g_depth_findfirstw = 0;
thread_local int g_depth_findfirsta = 0;
thread_local int g_depth_sfp = 0;
thread_local int g_depth_readfile = 0;
thread_local int g_depth_mapping = 0;
thread_local int g_depth_mapview = 0;
thread_local int g_depth_mapviewex = 0;
thread_local int g_depth_ntcreatesection = 0;
thread_local int g_depth_ntmapview = 0;

struct Scope {
  int& d;
  const bool outer;
  explicit Scope(int& depth) : d(depth), outer(depth == 0) { ++d; }
  ~Scope() { --d; }
};

// mapping handle -> source path (small ring; map handles are few and short-lived).
HandleEntry g_mappings[64];
std::atomic<unsigned> g_mapping_seq{0};

void TrackMapping(HANDLE m, const char* name) {
  if (m == nullptr || m == INVALID_HANDLE_VALUE) return;
  const unsigned i = g_mapping_seq.fetch_add(1, std::memory_order_relaxed);
  g_mappings[i & 63].h = m;
  std::snprintf(g_mappings[i & 63].name, kNameCap, "%s", name != nullptr ? name : "?");
}

const char* NameOfMapping(HANDLE m) {
  for (const HandleEntry& e : g_mappings) {
    if (e.h == m) return e.name;
  }
  return nullptr;
}

// section handle -> backing path (ntdll path: the engine may section the chunk
// files itself, in which case neither CreateFileMappingW nor MapViewOfFile runs).
HandleEntry g_sections[64];
std::atomic<unsigned> g_section_seq{0};

void TrackSection(HANDLE s, const char* name) {
  if (s == nullptr || s == INVALID_HANDLE_VALUE) return;
  const unsigned i = g_section_seq.fetch_add(1, std::memory_order_relaxed);
  g_sections[i & 63].h = s;
  std::snprintf(g_sections[i & 63].name, kNameCap, "%s", name != nullptr ? name : "?");
}

const char* NameOfSection(HANDLE s) {
  for (const HandleEntry& e : g_sections) {
    if (e.h == s) return e.name;
  }
  return nullptr;
}

// The 30 BigFile chunk files are opened before DBHook injects, so the handle
// table above has no entry for them. Ask the kernel for the path instead.
bool ResolveHandlePath(HANDLE h, char* out, std::size_t cap) {
  out[0] = '\0';
  if (h == nullptr || h == INVALID_HANDLE_VALUE || cap < 2) return false;
  wchar_t wbuf[512];
  wbuf[0] = L'\0';
  const DWORD n =
      GetFinalPathNameByHandleW(h, wbuf, 512, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
  if (n == 0 || n >= 512) return false;
  WideToNarrow(wbuf, out, cap);
  return out[0] != '\0';
}

// --- mapped-file survey -----------------------------------------------------
// If the engine *maps* a chunk file instead of reading it, the Win32 read hooks
// can never fire and the resource bytes live in a mapped view we could address
// directly. GetMappedFileNameW names each mapped region, so a VirtualQuery walk
// says exactly which chunk files are mapped, where, and how large.
using GetMappedFileNameWFn = DWORD(WINAPI*)(HANDLE, LPVOID, LPWSTR, DWORD);

GetMappedFileNameWFn ResolveMappedFileName() {
  const HMODULE k32 = GetModuleHandleA("kernel32.dll");
  FARPROC p = k32 != nullptr ? GetProcAddress(k32, "K32GetMappedFileNameW") : nullptr;
  if (p == nullptr) {
    const HMODULE ps = LoadLibraryA("psapi.dll");
    p = ps != nullptr ? GetProcAddress(ps, "GetMappedFileNameW") : nullptr;
  }
  return reinterpret_cast<GetMappedFileNameWFn>(reinterpret_cast<void*>(p));
}

// Shared view logger: attribute a mapped view to its backing file from the base
// address the kernel returned, so views of pre-injection sections still name
// their BigFile chunk.
void LogView(const char* tag, const void* base, unsigned long long off, std::size_t size,
             const char* fallback) {
  char nb[kNameCap];
  nb[0] = '\0';
  if (base != nullptr) {
    GetMappedFileNameWFn gmf = ResolveMappedFileName();
    if (gmf != nullptr) {
      wchar_t wbuf[512];
      wbuf[0] = L'\0';
      if (gmf(GetCurrentProcess(), const_cast<void*>(base), wbuf, 512) > 0) {
        WideToNarrow(wbuf, nb, sizeof(nb));
      }
    }
  }
  const char* file = nb[0] != '\0' ? nb : (fallback != nullptr && fallback[0] != '\0' ? fallback : "?");
  const bool hot = nb[0] != '\0'
                       ? (Interesting(nb) || HasCI(nb, "bigfile") || HasCI(nb, ".dat") ||
                          HasCI(nb, ".d0") || HasCI(nb, ".d1") || HasCI(nb, ".d2"))
                       : (fallback != nullptr && !SystemNoise(fallback));
  if (((hot && !SystemNoise(file)) || size >= (64ull << 20)) && WantLog(g_view_lines, kCapIo)) {
    LogInfo("ftrace %-10s base=%p off=%llu size=%zu file=\"%s\"", tag, base, off, size, file);
  }
}

struct MapRegion {
  const void* base;
  std::uint64_t size;
  char file[kNameCap];
};
MapRegion g_regions[64];
std::atomic<unsigned> g_region_count{0};

bool NoteRegion(const void* base, std::uint64_t size, const char* file) {
  const unsigned n = g_region_count.load(std::memory_order_acquire);
  const unsigned lim = n < 64 ? n : 64;
  for (unsigned i = 0; i < lim; ++i) {
    if (g_regions[i].base == base) return false;
  }
  const unsigned slot = g_region_count.fetch_add(1, std::memory_order_acq_rel);
  if (slot >= 64) return false;
  g_regions[slot].base = base;
  g_regions[slot].size = size;
  std::snprintf(g_regions[slot].file, kNameCap, "%s", file);
  return true;
}

void ScanMappings(const char* why) {
  if (!g_enabled.load(std::memory_order_relaxed)) return;
  GetMappedFileNameWFn gmf = ResolveMappedFileName();
  if (gmf == nullptr) return;
  SYSTEM_INFO si;
  GetSystemInfo(&si);
  std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(si.lpMinimumApplicationAddress);
  const std::uintptr_t end = reinterpret_cast<std::uintptr_t>(si.lpMaximumApplicationAddress);
  MEMORY_BASIC_INFORMATION mbi;
  while (addr < end) {
    if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == 0) break;
    const std::uintptr_t next = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    if (next <= addr) break;
    if ((mbi.Type == MEM_MAPPED || mbi.Type == MEM_IMAGE) &&
        mbi.RegionSize >= (64ull << 20)) {
      wchar_t wbuf[512];
      wbuf[0] = L'\0';
      if (gmf(GetCurrentProcess(), mbi.BaseAddress, wbuf, 512) > 0) {
        char nb[kNameCap];
        WideToNarrow(wbuf, nb, sizeof(nb));
        const bool hot = Interesting(nb) || HasCI(nb, ".dat") || HasCI(nb, ".d0") ||
                         HasCI(nb, ".d1") || HasCI(nb, ".d2");
        if (hot && NoteRegion(mbi.BaseAddress, mbi.RegionSize, nb) &&
            WantLog(g_io_lines, kCapIo)) {
          LogInfo("ftrace mappage  base=%p size=%llu prot=0x%x file=\"%s\" (%s)",
                  mbi.BaseAddress, static_cast<unsigned long long>(mbi.RegionSize), mbi.Protect,
                  nb, why);
        }
      }
    }
    addr = next;
  }
}

// Pre-existing-handle scan. A handle table is process-global, so this finds the
// BigFile archive even though it was opened before DBHook was injected (the
// reason runs #2-#4 saw no BigFile open at all).
HANDLE g_seen_handles[32];
std::atomic<unsigned> g_seen_handle_count{0};

bool NoteHandle(HANDLE h) {
  const unsigned n = g_seen_handle_count.load(std::memory_order_acquire);
  const unsigned lim = n < 32 ? n : 32;
  for (unsigned i = 0; i < lim; ++i) {
    if (g_seen_handles[i] == h) return false;
  }
  const unsigned slot = g_seen_handle_count.fetch_add(1, std::memory_order_acq_rel);
  if (slot >= 32) return false;
  g_seen_handles[slot] = h;
  return true;
}

void ScanHandles(const char* why) {
  if (!g_enabled.load(std::memory_order_relaxed)) return;
  unsigned found = 0;
  for (std::uintptr_t v = 4; v < 0x10000 && found < 16; v += 4) {
    const HANDLE h = reinterpret_cast<HANDLE>(v);
    if (GetFileType(h) != FILE_TYPE_DISK) continue;
    wchar_t wbuf[512];
    const DWORD n =
        GetFinalPathNameByHandleW(h, wbuf, 512, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (n == 0 || n >= 512) continue;
    char nb[kNameCap];
    WideToNarrow(wbuf, nb, sizeof(nb));
    if (HasCI(nb, "bigfile") || HasCI(nb, ".idx")) {
      if (!NoteHandle(h)) continue;
      LARGE_INTEGER sz;
      sz.QuadPart = 0;
      GetFileSizeEx(h, &sz);
      LogInfo("ftrace handle   h=%p size=%lld file=\"%s\" (%s)", h,
              static_cast<long long>(sz.QuadPart), nb, why);
      ++found;
    }
  }
}

// Minimal NT types (avoids including <winternl.h> and its conflicts).
struct NtUnicodeString {
  USHORT Length;
  USHORT MaximumLength;
  PWSTR Buffer;
};
struct NtObjectAttributes {
  ULONG Length;
  HANDLE RootDirectory;
  NtUnicodeString* ObjectName;
  ULONG Attributes;
  PVOID SecurityDescriptor;
  PVOID SecurityQualityOfService;
};
using NtReadFileFn = long(NTAPI*)(HANDLE, HANDLE, PVOID, PVOID, PVOID, PVOID, ULONG,
                                 PLARGE_INTEGER, PULONG);
using NtCreateFileFn = long(NTAPI*)(PHANDLE, ULONG, NtObjectAttributes*, PVOID, PLARGE_INTEGER,
                                    ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);

void* g_ntreadfile_tramp = nullptr;
void* g_ntcreatefile_tramp = nullptr;
std::atomic<std::uint64_t> g_nt_lines{0};
thread_local int g_depth_ntreadfile = 0;
thread_local int g_depth_ntcreatefile = 0;

// --- resident-payload scan --------------------------------------------------
// Runs #1-#7 proved the engine's archive reads are invisible to every
// Win32/NT file API we can hook (no ReadFile, no NtReadFile, no MapViewOfFile,
// no NtMapViewOfSection, no CreateFileMappingW on a chunk) - the bytes are
// already resident by the time DBHook sees them. So substitution cannot sit on
// the load path; it has to patch the resource where the engine keeps it.
// This scan proves residency by looking for strings that exist only inside
// UI_MENU_RESOURCE/217.
struct Needle {
  const char* what;
  std::vector<char> pat;
};

std::vector<Needle> g_needles;
bool g_needles_built = false;

void AddNeedle(const char* what_ascii, const char* what_wide, const char* text) {
  const std::size_t n = std::strlen(text);
  Needle a;
  a.what = what_ascii;
  a.pat.assign(text, text + n);
  g_needles.push_back(std::move(a));

  // GFx string pools are UTF-8 on disk but scaleform hands strings to the
  // engine as UTF-16, so the same text is resident in either encoding.
  Needle w;
  w.what = what_wide;
  w.pat.resize(n * 2);
  for (std::size_t i = 0; i < n; ++i) {
    w.pat[i * 2] = text[i];
    w.pat[i * 2 + 1] = '\0';
  }
  g_needles.push_back(std::move(w));
}

void AddRawNeedle(const char* what, const char* bytes, std::size_t len) {
  Needle n;
  n.what = what;
  n.pat.assign(bytes, bytes + len);
  g_needles.push_back(std::move(n));
}

void BuildNeedles() {
  if (g_needles_built) return;
  g_needles_built = true;
  AddNeedle("fpsA", "fpsW", "$GUI_MENU_OPTIONS_VIDEO_FPSLIMIT");
  AddNeedle("gfxA", "gfxW", "MENU_OPTIONS_PC.gfx");
  // GFx movie header: "GFX", version 0x10, then the bytes that follow the
  // (patch-shifted) length field. This lands directly on blob offset 0x171.
  static const char kGfxHdr[] = "\x47\x46\x58\x10\x88\x00\x01\x2c\x00\x00\x00\x2a";
  AddRawNeedle("gfxHdr", kGfxHdr, sizeof(kGfxHdr) - 1);
  // AS3 ABC bytecode of the FPSLIMIT getter (method body 1904): the "30" and
  // "60" choice blocks. The engine keeps the parsed ABC verbatim in memory, so
  // this 32-byte signature is the substitution anchor. Its second half is the
  // block we rewrite to label "Unlimited" (value 4), both of which already
  // exist in the ABC constant pool.
  static const char kFpsCode[] =
      "\x2a\x24\x00\x5d\x47\x2c\x96\x1e\x24\x00\x4a\x47\x02\x61\xec\x18"
      "\x2a\x24\x01\x5d\x47\x2c\x97\x1e\x24\x01\x4a\x47\x02\x61\xec\x18";
  AddRawNeedle("fpsCode", kFpsCode, sizeof(kFpsCode) - 1);
}

// The scan must never match its own patterns (kNeedles used to live in this
// DLL and produced a false hit in run #9/#10).
std::uintptr_t g_self_lo = 0;
std::uintptr_t g_self_hi = 0;

void InitSelfRange() {
  if (g_self_hi != 0) return;
  HMODULE self = nullptr;
  if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCSTR>(&InitSelfRange), &self) &&
      self != nullptr) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(self);
    const auto* nt =
        reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const char*>(self) + dos->e_lfanew);
    g_self_lo = reinterpret_cast<std::uintptr_t>(self);
    g_self_hi = g_self_lo + nt->OptionalHeader.SizeOfImage;
  }
}

struct MemHit {
  const void* at;
  const void* region;
  std::size_t region_size;
  DWORD protect;
  DWORD type;
  char what[16];
};
MemHit g_hits[48];
std::atomic<unsigned> g_hit_count{0};

// Defined below; called inline the moment the ABC choice blocks are seen so a
// substitution never waits for the (slow) pass to finish.
void NoteFpsBlock(const MemHit& h);
void NoteFpsPool(const MemHit& h);

bool RegionReadable(DWORD protect) {
  if ((protect & PAGE_GUARD) != 0 || (protect & PAGE_NOACCESS) != 0) return false;
  switch (protect & 0xff) {
    case PAGE_READONLY:
    case PAGE_READWRITE:
    case PAGE_WRITECOPY:
    case PAGE_EXECUTE_READ:
    case PAGE_EXECUTE_READWRITE:
    case PAGE_EXECUTE_WRITECOPY:
      return true;
    default:
      return false;
  }
}

const char* FindBytes(const char* hay, std::size_t hay_len, const char* needle,
                      std::size_t needle_len) {
  if (needle_len == 0 || hay_len < needle_len) return nullptr;
  const char* end = hay + (hay_len - needle_len);
  for (const char* p = hay; p <= end; ++p) {
    if (*p == needle[0] && std::memcmp(p, needle, needle_len) == 0) return p;
  }
  return nullptr;
}

void RecordHit(const char* what, const void* at, const void* region, std::size_t rsize,
               DWORD prot, DWORD type) {
  const unsigned n = g_hit_count.fetch_add(1, std::memory_order_relaxed);
  MemHit h;
  h.at = at;
  h.region = region;
  h.region_size = rsize;
  h.protect = prot;
  h.type = type;
  std::snprintf(h.what, sizeof(h.what), "%s", what);
  if (n < 48) g_hits[n] = h;
  if (std::strcmp(what, "fpsCode") == 0) {
    NoteFpsBlock(h);
  } else if (std::strcmp(what, "fpsW") == 0) {
    NoteFpsPool(h);
  }
}

void ScanRegion(const void* base, std::size_t size, std::uint64_t* budget, DWORD prot,
                DWORD type) {
  std::size_t maxlen = 0;
  for (const Needle& n : g_needles) {
    if (n.pat.size() > maxlen) maxlen = n.pat.size();
  }
  if (maxlen == 0) return;
  const std::size_t kChunk = 4u << 20;
  std::vector<char> buf(kChunk + maxlen);
  const char* rbase = static_cast<const char*>(base);
  std::size_t off = 0;
  while (off + maxlen <= size && *budget >= maxlen) {
    std::size_t want = kChunk + maxlen - 1;
    if (want > size - off) want = size - off;
    SIZE_T got = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), rbase + off, buf.data(), want, &got) || got == 0) {
      *budget -= (want < *budget ? want : *budget);
      off += kChunk;
      continue;
    }
    *budget -= got;
    for (const Needle& n : g_needles) {
      const std::size_t len = n.pat.size();
      if (got < len) continue;
      const char* cur = buf.data();
      int found = 0;
      while (found < 8) {
        const char* hit =
            FindBytes(cur, got - static_cast<std::size_t>(cur - buf.data()), n.pat.data(), len);
        if (hit == nullptr) break;
        RecordHit(n.what, rbase + off + (hit - buf.data()), base, size, prot, type);
        ++found;
        cur = hit + 1;
      }
    }
    if (got < maxlen) break;
    off += got - (maxlen - 1);
  }
}

void ScanAllNeedles() {
  std::uint64_t budget = 3ull << 30;  // per-round read budget: keep the probe cheap
  unsigned regions = 0;
  std::uintptr_t addr = 0x10000;
  while (addr < 0x7ffffffeffffull && budget > 0) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == 0) break;
    const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
    const std::uintptr_t next = base + mbi.RegionSize;
    if (next <= addr) break;
    const bool self = g_self_hi > g_self_lo && base < g_self_hi && next > g_self_lo;
    if (!self && mbi.State == MEM_COMMIT && RegionReadable(mbi.Protect) &&
        mbi.RegionSize >= 8 && mbi.RegionSize <= (64ull << 20)) {
      ScanRegion(mbi.BaseAddress, mbi.RegionSize, &budget, mbi.Protect, mbi.Type);
      if ((++regions % 4000) == 0) {
        LogInfo("ftrace memscan  regions=%u hits=%u", regions,
                g_hit_count.load(std::memory_order_relaxed));
      }
    }
    addr = next;
  }
  LogInfo("ftrace memscan  pass regions=%u hits=%u left=%lluMB", regions,
          g_hit_count.load(std::memory_order_relaxed),
          static_cast<unsigned long long>(budget >> 20));
}

void HexDump(char* out, std::size_t cap, const void* p, std::size_t n) {
  if (cap < 3) return;
  out[0] = '\0';
  std::size_t used = 0;
  for (std::size_t i = 0; i < n && used + 4 < cap; ++i) {
    std::snprintf(out + used, 4, "%02x ", static_cast<const unsigned char*>(p)[i]);
    used += 3;
  }
}

void LogHitDetails(const MemHit& h) {
  char file[kNameCap];
  file[0] = '\0';
  GetMappedFileNameWFn gmf = ResolveMappedFileName();
  if (gmf != nullptr) {
    wchar_t wbuf[512];
    wbuf[0] = L'\0';
    if (gmf(GetCurrentProcess(), const_cast<void*>(h.region), wbuf, 512) > 0) {
      WideToNarrow(wbuf, file, sizeof(file));
    }
  }
  LogInfo("ftrace memhit   what=%s at=%p region=%p size=%zu type=0x%x prot=0x%x file=\"%s\"",
          h.what, h.at, h.region, h.region_size, static_cast<unsigned>(h.type),
          static_cast<unsigned>(h.protect), file[0] != '\0' ? file : "?");

  char hex[3 * 32 + 1];
  HexDump(hex, sizeof(hex), h.region, 32);
  LogInfo("ftrace memhead  base=%p %s", h.region, hex);
  HexDump(hex, sizeof(hex), h.at, 32);
  LogInfo("ftrace membyte  at=%p %s", h.at, hex);
}

std::atomic<unsigned> g_ref_lines{0};

void LogRef(std::uintptr_t at, const char* label) {
  if (g_ref_lines.fetch_add(1, std::memory_order_relaxed) >= 24) return;
  MEMORY_BASIC_INFORMATION mbi;
  std::memset(&mbi, 0, sizeof(mbi));
  VirtualQuery(reinterpret_cast<LPCVOID>(at), &mbi, sizeof(mbi));
  char file[kNameCap];
  file[0] = '\0';
  GetMappedFileNameWFn gmf = ResolveMappedFileName();
  if (gmf != nullptr) {
    wchar_t wbuf[512];
    wbuf[0] = L'\0';
    if (gmf(GetCurrentProcess(), reinterpret_cast<LPVOID>(at), wbuf, 512) > 0) {
      WideToNarrow(wbuf, file, sizeof(file));
    }
  }
  char ctx[3 * 32 + 1];
  const char* from = reinterpret_cast<const char*>(at) - 8;
  if (!IsReadable(from, 32)) from = reinterpret_cast<const char*>(at);
  HexDump(ctx, sizeof(ctx), from, 32);
  LogInfo("ftrace memref   label=%s at=%p region=%p size=%zu type=0x%x file=\"%s\" ctx8=%s",
          label, reinterpret_cast<void*>(at), mbi.BaseAddress,
          static_cast<std::size_t>(mbi.RegionSize), static_cast<unsigned>(mbi.Type),
          file[0] != '\0' ? file : "?", ctx);
}

void ScanForPointerValue(std::uintptr_t value, const char* label) {
  char want[8];
  std::memcpy(want, &value, sizeof(want));
  std::vector<char> buf(1u << 20);
  std::uintptr_t addr = 0x10000;
  while (addr < 0x7ffffffeffffull) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == 0) break;
    const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
    const std::uintptr_t next = base + mbi.RegionSize;
    if (next <= addr) break;
    const bool self = g_self_hi > g_self_lo && base < g_self_hi && next > g_self_lo;
    if (!self && mbi.State == MEM_COMMIT && RegionReadable(mbi.Protect) &&
        mbi.RegionSize <= (64ull << 20)) {
      for (std::size_t off = 0; off < mbi.RegionSize; off += buf.size()) {
        std::size_t n = buf.size();
        if (n > mbi.RegionSize - off) n = mbi.RegionSize - off;
        SIZE_T got = 0;
        if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const char*>(base) + off,
                               buf.data(), n, &got) ||
            got < 8) {
          continue;
        }
        for (SIZE_T i = 0; i + 8 <= got; ++i) {
          if (std::memcmp(buf.data() + i, want, 8) == 0) {
            LogRef(base + off + i, label);
            if (g_ref_lines.load(std::memory_order_relaxed) >= 24) return;
          }
        }
      }
    }
    addr = next;
  }
}

// Load the patched resource that modui.py produced, so an in-memory hit can be
// mapped back to an exact blob offset instead of relying on guessed offsets.
std::vector<char> g_blob;
bool g_blob_tried = false;

void LoadBlob() {
  if (g_blob_tried) return;
  g_blob_tried = true;
  char exe[MAX_PATH];
  const DWORD n = GetModuleFileNameA(nullptr, exe, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return;
  char* slash = std::strrchr(exe, '\\');
  if (slash == nullptr) return;
  slash[1] = '\0';
  char path[MAX_PATH + 64];
  std::snprintf(path, sizeof(path), "%smods\\comui\\UI_MENU_RESOURCE_217.bin", exe);
  HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) {
    LogWarn("ftrace memblob  open failed err=%lu path=%s", GetLastError(), path);
    return;
  }
  LARGE_INTEGER sz;
  sz.QuadPart = 0;
  if (GetFileSizeEx(f, &sz) && sz.QuadPart > 0x200 && sz.QuadPart < (64ll << 20)) {
    g_blob.resize(static_cast<std::size_t>(sz.QuadPart));
    DWORD got = 0;
    if (ReadFile(f, g_blob.data(), static_cast<DWORD>(g_blob.size()), &got, nullptr) && got > 0) {
      g_blob.resize(got);
    } else {
      g_blob.clear();
    }
  }
  CloseHandle(f);
  LogInfo("ftrace memblob  size=%zu path=%s", g_blob.size(), path);
}

long long MatchBytes(const char* mem, const char* blob, std::size_t n) {
  if (!IsReadable(mem, n)) return -1;
  long long m = 0;
  for (std::size_t k = 0; k < n; ++k) {
    if (mem[k] == blob[k]) ++m;
  }
  return m;
}

// Take the 12-byte GFx header (or a 40-byte window at the ASCII binding), find
// it in the blob, and derive the memory address that corresponds to blob offset
// 0 (COM_CONT envelope) or 0x171 (embedded movie). Only a 64/64 byte match is
// accepted; the pointer is then used to scan for referencing cache entries.
bool AlignAgainstBlob(std::uintptr_t* target, const char** label) {
  LoadBlob();
  if (g_blob.size() < 0x200) return false;
  const unsigned n = g_hit_count.load(std::memory_order_relaxed);

  // Best case: the movie header itself is resident, so 0x171 is known.
  for (unsigned i = 0; i < n && i < 48; ++i) {
    const MemHit& h = g_hits[i];
    if (std::strcmp(h.what, "gfxHdr") != 0) continue;
    const char* movie = static_cast<const char*>(h.at);
    const long long mm = MatchBytes(movie, g_blob.data() + 0x171, 64);
    const char* res = movie - 0x171;
    const long long rm = MatchBytes(res, g_blob.data(), 64);
    LogInfo("ftrace memalign src=gfxHdr res=%p resmatch=%lld gfx=%p gfxmatch=%lld", res, rm,
            movie, mm);
    if (rm == 64) {
      *target = reinterpret_cast<std::uintptr_t>(res);
      *label = "res";
      return true;
    }
    if (mm == 64) {
      *target = reinterpret_cast<std::uintptr_t>(movie);
      *label = "gfx";
      return true;
    }
  }

  // Otherwise locate the ASCII binding in the blob with a unique window (the
  // 24-byte prefix occurs 31 times; the full binding is unique).
  const std::size_t siglen = 40;
  for (unsigned i = 0; i < n && i < 48; ++i) {
    const MemHit& h = g_hits[i];
    if (std::strcmp(h.what, "fpsA") != 0) continue;
    const char* mem = static_cast<const char*>(h.at);
    if (!IsReadable(mem, siglen)) continue;
    const char* cur = g_blob.data();
    const char* endp = g_blob.data() + g_blob.size();
    int tries = 0;
    while (cur < endp && tries < 8) {
      const char* found = FindBytes(cur, static_cast<std::size_t>(endp - cur), mem, siglen);
      if (found == nullptr) break;
      ++tries;
      const long long blob_off = static_cast<long long>(found - g_blob.data());
      const char* movie = mem - (blob_off - 0x171);
      const char* res = movie - 0x171;
      const long long rm = MatchBytes(res, g_blob.data(), 64);
      const long long mm = MatchBytes(movie, g_blob.data() + 0x171, 64);
      LogInfo("ftrace memalign blob_off=0x%llx res=%p resmatch=%lld gfx=%p gfxmatch=%lld",
              static_cast<unsigned long long>(blob_off), res, rm, movie, mm);
      if (rm == 64) {
        *target = reinterpret_cast<std::uintptr_t>(res);
        *label = "res";
        return true;
      }
      if (mm == 64) {
        *target = reinterpret_cast<std::uintptr_t>(movie);
        *label = "gfx";
        return true;
      }
      cur = found + 1;
    }
  }
  return false;
}

// --- AS3 substitution: rewrite the parsed FPSLIMIT getter in place ----------
// The engine parses MENU_OPTIONS_PC.gfx's ABC block into memory and keeps the
// method bytecode verbatim, so the choice list can be rewritten without
// touching the archive. Both the label ("Unlimited", ABC pool index 3890) and
// the enum value (4) already exist in the original file, so this is a
// same-size, 2-byte change.
std::atomic<std::uintptr_t> g_fps_block{0};
std::atomic<std::uintptr_t> g_fps_region{0};
std::atomic<std::size_t> g_fps_region_size{0};
std::atomic<bool> g_subst_enabled{false};

const unsigned char kFpsOld[16] = {0x2a, 0x24, 0x01, 0x5d, 0x47, 0x2c, 0x97, 0x1e,
                                   0x24, 0x01, 0x4a, 0x47, 0x02, 0x61, 0xec, 0x18};
const unsigned char kFpsNew[16] = {0x2a, 0x24, 0x01, 0x5d, 0x47, 0x2c, 0xb2, 0x1e,
                                   0x24, 0x04, 0x4a, 0x47, 0x02, 0x61, 0xec, 0x18};

bool ApplyFpsPatch() {
  const std::uintptr_t block = g_fps_block.load(std::memory_order_relaxed);
  if (block == 0) return false;
  char* p = reinterpret_cast<char*>(block);
  if (!IsReadable(p, sizeof(kFpsOld))) return false;
  if (std::memcmp(p, kFpsNew, sizeof(kFpsNew)) == 0) return true;
  if (std::memcmp(p, kFpsOld, sizeof(kFpsOld)) != 0) {
    LogInfo("ftrace mempatch unexpected block=%p", static_cast<void*>(p));
    return false;
  }
  DWORD old = 0;
  if (!VirtualProtect(p, sizeof(kFpsNew), PAGE_READWRITE, &old)) {
    LogInfo("ftrace mempatch vprotect failed block=%p err=%lu", static_cast<void*>(p),
            GetLastError());
    return false;
  }
  std::memcpy(p, kFpsNew, sizeof(kFpsNew));
  DWORD tmp = 0;
  VirtualProtect(p, sizeof(kFpsNew), old, &tmp);
  LogInfo("ftrace mempatch fps block=%p -> \"Unlimited\" (value 4)", static_cast<void*>(p));
  return true;
}

void NoteFpsBlock(const MemHit& h) {
  // The needle spans both 16-byte choice blocks; the one to rewrite is #2.
  const std::uintptr_t block = reinterpret_cast<std::uintptr_t>(h.at) + 16;
  const std::uintptr_t prev = g_fps_block.exchange(block, std::memory_order_relaxed);
  g_fps_region.store(reinterpret_cast<std::uintptr_t>(h.region), std::memory_order_relaxed);
  g_fps_region_size.store(h.region_size, std::memory_order_relaxed);
  if (!g_subst_enabled.load(std::memory_order_relaxed)) {
    if (prev != block) {
      LogInfo("ftrace memplan choose-block=%p (bigfile_subst=0: plan only)",
              reinterpret_cast<void*>(block));
    }
    return;
  }
  ApplyFpsPatch();
}

// --- parsed string pool -----------------------------------------------------
// The ABC can only be patched before Scaleform decodes it, which we keep losing
// by ~1.5 s. The *string pool* that the options row renders from, however, is
// long-lived UTF-16 data that is not re-decoded, so it can be rewritten at any
// time. Dump its neighbourhood once, then relabel the "60" choice to "90" as a
// visible marker that this pool really feeds the FPS row.
std::atomic<std::uintptr_t> g_pool_hit{0};

void NoteFpsPool(const MemHit& h) {
  if (g_pool_hit.exchange(reinterpret_cast<std::uintptr_t>(h.at)) != 0) return;
  const char* p = static_cast<const char*>(h.at);
  if (!IsReadable(p, 192)) {
    LogInfo("ftrace mempool hit=%p (unreadable)", static_cast<const void*>(h.at));
    return;
  }
  char hex[3 * 192 + 1];
  HexDump(hex, sizeof(hex), p, 192);
  LogInfo("ftrace mempool hit=%p %s", static_cast<const void*>(h.at), hex);
  if (!g_subst_enabled.load(std::memory_order_relaxed)) return;
  if (!IsReadable(p, 2048)) return;

  // UTF-16 "30" + NUL16 + "60", else the same without separators.
  static const char kSigNul[] = "\x33\x00\x30\x00\x00\x00\x36\x00\x30\x00";
  static const char kSigPlain[] = "\x33\x00\x30\x00\x36\x00\x30\x00";
  const char* hit = FindBytes(p, 2048, kSigNul, sizeof(kSigNul) - 1);
  std::size_t skip = 6;
  if (hit == nullptr) {
    hit = FindBytes(p, 2048, kSigPlain, sizeof(kSigPlain) - 1);
    skip = 4;
  }
  if (hit == nullptr) {
    LogInfo("ftrace mempool labels not found after binding");
    return;
  }
  char* label = const_cast<char*>(hit) + skip;  // first wchar of "60"
  DWORD old = 0;
  if (!VirtualProtect(label, 4, PAGE_READWRITE, &old)) {
    LogInfo("ftrace mempool vprotect failed err=%lu", static_cast<unsigned long>(GetLastError()));
    return;
  }
  label[0] = '9';  // "60" -> "90"
  DWORD tmp = 0;
  VirtualProtect(label, 4, old, &tmp);
  LogInfo("ftrace mempool relabel \"60\" -> \"90\" at=%p", static_cast<void*>(label));
}

// --- fast targeted poll -----------------------------------------------------
// A full address-space walk takes ~35 s - far too slow: Scaleform decodes the
// ABC when the options resource is parsed (~14 s in), and only a patch applied
// *before* that decode can change behaviour. So poll only the kind of
// allocation a 1.2 MB resource blob lands in (large, private, writable) and
// scan each new one once, every 150 ms.
struct SeenRegion {
  std::uintptr_t base;
  std::size_t size;
};
SeenRegion g_seen[512];
unsigned g_seen_count = 0;

unsigned ScanNewRegions() {
  unsigned scanned = 0;
  std::uint64_t budget = 256ull << 20;
  std::uintptr_t addr = 0x10000;
  while (addr < 0x7ffffffeffffull && budget > 0) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == 0) break;
    const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
    const std::uintptr_t next = base + mbi.RegionSize;
    if (next <= addr) break;
    const bool self = g_self_hi > g_self_lo && base < g_self_hi && next > g_self_lo;
    if (!self && mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE &&
        (mbi.Protect & 0xff) == PAGE_READWRITE && mbi.RegionSize >= (64u << 10) &&
        mbi.RegionSize <= (64ull << 20)) {
      bool known = false;
      for (unsigned i = 0; i < g_seen_count; ++i) {
        if (g_seen[i].base == base && g_seen[i].size == mbi.RegionSize) {
          known = true;
          break;
        }
      }
      if (!known) {
        if (g_seen_count < 512) {
          g_seen[g_seen_count].base = base;
          g_seen[g_seen_count].size = mbi.RegionSize;
          ++g_seen_count;
        }
        ScanRegion(mbi.BaseAddress, mbi.RegionSize, &budget, mbi.Protect, mbi.Type);
        ++scanned;
      }
    }
    addr = next;
  }
  return scanned;
}

DWORD WINAPI MemScanThread(LPVOID) {
  LogInfo("ftrace memscan  thread begin");
  BuildNeedles();
  InitSelfRange();
  LogInfo("ftrace memscan  self=%p..%p needles=%zu subst=%d", reinterpret_cast<void*>(g_self_lo),
          reinterpret_cast<void*>(g_self_hi), g_needles.size(),
          g_subst_enabled.load(std::memory_order_relaxed) ? 1 : 0);
  bool ever_seen = false;
  for (int round = 0; round < 900; ++round) {
    Sleep(round == 0 ? 1000 : 150);
    if (!g_enabled.load(std::memory_order_relaxed)) return 0;
    g_hit_count.store(0, std::memory_order_relaxed);
    const unsigned fresh = ScanNewRegions();
    const unsigned n = g_hit_count.load(std::memory_order_relaxed);
    bool seen_fps = false;
    for (unsigned i = 0; i < n && i < 48; ++i) {
      if (std::strcmp(g_hits[i].what, "fpsCode") == 0) {
        seen_fps = true;
        ever_seen = true;
      }
    }
    if (seen_fps || g_fps_block.load(std::memory_order_relaxed) != 0) {
      // Re-validate every round: a reload may restore or relocate the block.
      ApplyFpsPatch();
    }
    if (seen_fps || (round % 40) == 39) {
      LogInfo("ftrace memscan  round=%d new_regions=%u hits=%u fps=%d block=%p", round, fresh, n,
              seen_fps ? 1 : 0,
              reinterpret_cast<void*>(g_fps_block.load(std::memory_order_relaxed)));
    }
    // Forget which regions were scanned so a recycled allocation is re-checked.
    if ((round % 40) == 39) g_seen_count = 0;
    if (round == 300) {
      // Safety net: one full walk in case the blob is not a large private block.
      LogInfo("ftrace memscan  full walk begin");
      ScanAllNeedles();
      LogInfo("ftrace memscan  full walk end hits=%u",
              g_hit_count.load(std::memory_order_relaxed));
    }
  }
  const unsigned n = g_hit_count.load(std::memory_order_relaxed);
  for (unsigned i = 0; i < n && i < 48; ++i) {
    LogHitDetails(g_hits[i]);
  }
  LogInfo("ftrace mempatch final block=%p seen=%d subst=%d",
          reinterpret_cast<void*>(g_fps_block.load(std::memory_order_relaxed)), ever_seen ? 1 : 0,
          g_subst_enabled.load(std::memory_order_relaxed) ? 1 : 0);
  return 0;
}

}  // namespace

bool BigfileTraceConfigured() {
  return ConfigGetBool("bigfile_trace", "DBH_BIGFILE_TRACE", false);
}

extern "C" {

// Game code: named loose-file stream ctor.
void* DetourStreamCtor(void* obj, const char* name, unsigned flags, void* a4, void* a5, void* a6,
                       unsigned a7) {
  StreamCtorFn fn = reinterpret_cast<StreamCtorFn>(g_ctor_tramp);
  void* ret = fn(obj, name, flags, a4, a5, a6, a7);
  if (name != nullptr && IsReadable(name, 1) && WantLog(g_ctor_lines, kCapCtor)) {
    char nm[kNameCap];
    std::size_t i = 0;
    for (; i + 1 < sizeof(nm); ++i) {
      if (!IsReadable(name + i, 1)) break;
      nm[i] = name[i];
      if (name[i] == '\0') break;
    }
    nm[i] = '\0';
    LogInfo("ftrace ctor     obj=%p flags=%u name=\"%s\"", obj, flags, nm);
    // Opening the Options screen re-creates GraphicOptions.JSON: a good moment
    // to re-scan for the (long since opened) archive handles.
    if (HasCI(nm, "graphicoptions")) ScanHandles("options");
  }
  ScanMappings("ctor");
  return ret;
}

HANDLE WINAPI DetourCreateFileW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa,
                                DWORD disp, DWORD flags, HANDLE tmpl) {
  CreateFileWFn fn = reinterpret_cast<CreateFileWFn>(g_createfilew_tramp);
  Scope scope(g_depth_createfilew);
  HANDLE h = fn(path, access, share, sa, disp, flags, tmpl);
  if (!scope.outer) return h;
  char nm[kNameCap];
  WideToNarrow(path, nm, sizeof(nm));
  if (nm[0] != '\0' && !OwnNoise(nm) && !SystemNoise(nm)) {
    TrackHandle(h, nm);
    if (h != INVALID_HANDLE_VALUE && WantLog(g_open_lines, kCapOpen)) {
      LogInfo("ftrace openW    h=%p disp=%u file=\"%s\"", h, disp, nm);
    }
  }
  return h;
}

HANDLE WINAPI DetourCreateFileA(LPCSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa,
                                DWORD disp, DWORD flags, HANDLE tmpl) {
  CreateFileAFn fn = reinterpret_cast<CreateFileAFn>(g_createfilea_tramp);
  Scope scope(g_depth_createfilea);
  HANDLE h = fn(path, access, share, sa, disp, flags, tmpl);
  if (!scope.outer) return h;
  if (path != nullptr && IsReadable(path, 1)) {
    char nm[kNameCap];
    std::snprintf(nm, sizeof(nm), "%s", path);
    if (!OwnNoise(nm) && !SystemNoise(nm)) {
      TrackHandle(h, nm);
      if (h != INVALID_HANDLE_VALUE && WantLog(g_open_lines, kCapOpen)) {
        LogInfo("ftrace openA    h=%p disp=%u file=\"%s\"", h, disp, nm);
      }
    }
  }
  return h;
}

HANDLE WINAPI DetourFindFirstFileW(LPCWSTR pattern, LPWIN32_FIND_DATAW data) {
  FindFirstFileWFn fn = reinterpret_cast<FindFirstFileWFn>(g_findfirstw_tramp);
  Scope scope(g_depth_findfirstw);
  HANDLE h = fn(pattern, data);
  if (!scope.outer) return h;
  char nm[kNameCap];
  WideToNarrow(pattern, nm, sizeof(nm));
  if (nm[0] != '\0' && !OwnNoise(nm) && !SystemNoise(nm) && WantLog(g_find_lines, kCapFind)) {
    LogInfo("ftrace findW    file=\"%s\" -> %s", nm, h != INVALID_HANDLE_VALUE ? "hit" : "none");
  }
  return h;
}

HANDLE WINAPI DetourFindFirstFileA(LPCSTR pattern, LPWIN32_FIND_DATAA data) {
  FindFirstFileAFn fn = reinterpret_cast<FindFirstFileAFn>(g_findfirsta_tramp);
  Scope scope(g_depth_findfirsta);
  HANDLE h = fn(pattern, data);
  if (!scope.outer) return h;
  if (pattern != nullptr && IsReadable(pattern, 1)) {
    char nm[kNameCap];
    std::snprintf(nm, sizeof(nm), "%s", pattern);
    if (!OwnNoise(nm) && !SystemNoise(nm) && WantLog(g_find_lines, kCapFind)) {
      LogInfo("ftrace findA    file=\"%s\" -> %s", nm, h != INVALID_HANDLE_VALUE ? "hit" : "none");
    }
  }
  return h;
}

BOOL WINAPI DetourSetFilePointerEx(HANDLE h, LARGE_INTEGER dist, PLARGE_INTEGER newpos,
                                   DWORD method) {
  SetFilePointerExFn fn = reinterpret_cast<SetFilePointerExFn>(g_setfpex_tramp);
  Scope scope(g_depth_sfp);
  char hb[kNameCap];
  hb[0] = '\0';
  const char* name = NameOfHandle(h);
  if (name == nullptr && ResolveHandlePath(h, hb, sizeof(hb))) name = hb;
  const BOOL ok = fn(h, dist, newpos, method);
  if (scope.outer && name != nullptr && WantLog(g_io_lines, kCapIo)) {
    LogInfo("ftrace seek     h=%p off=%lld method=%u file=\"%s\"",
            h, static_cast<long long>(dist.QuadPart), method, name);
  }
  return ok;
}

BOOL WINAPI DetourReadFile(HANDLE h, LPVOID buf, DWORD to_read, LPDWORD read, LPOVERLAPPED ov) {
  ReadFileFn fn = reinterpret_cast<ReadFileFn>(g_readfile_tramp);
  Scope scope(g_depth_readfile);
  char hb[kNameCap];
  hb[0] = '\0';
  const char* name = NameOfHandle(h);
  if (name == nullptr && ResolveHandlePath(h, hb, sizeof(hb))) name = hb;
  const BOOL ok = fn(h, buf, to_read, read, ov);
  if (scope.outer) {
    const DWORD got = (read != nullptr && IsReadable(read, sizeof(DWORD))) ? *read : 0;
    const bool hot = (name != nullptr && Interesting(name)) || got >= 4096;
    if (got > 0 && hot && WantLog(g_io_lines, kCapIo)) {
      LogInfo("ftrace read     h=%p want=%u got=%u file=\"%s\"", h, to_read, got,
              name != nullptr ? name : "?");
    }
  }
  return ok;
}

HANDLE WINAPI DetourCreateFileMappingW(HANDLE h, LPSECURITY_ATTRIBUTES sa, DWORD protect,
                                       DWORD high, DWORD low, LPCWSTR name) {
  CreateFileMappingWFn fn = reinterpret_cast<CreateFileMappingWFn>(g_mappingw_tramp);
  Scope scope(g_depth_mapping);
  HANDLE m = fn(h, sa, protect, high, low, name);
  char hb[kNameCap];
  hb[0] = '\0';
  const char* src = NameOfHandle(h);
  if (src == nullptr && ResolveHandlePath(h, hb, sizeof(hb))) src = hb;
  if (scope.outer) {
    const unsigned long long sz = (static_cast<unsigned long long>(high) << 32) | low;
    TrackMapping(m, src != nullptr ? src : "?");
    // Only archive-backed mappings matter; the HID/.PNF enumeration otherwise
    // burns the whole log budget in seconds (run #7: 1,994 lines of PNF).
    const bool hot = (src != nullptr && (HasCI(src, "bigfile") || HasCI(src, ".dat") ||
                                         HasCI(src, ".d0") || HasCI(src, ".d1") ||
                                         HasCI(src, ".d2"))) ||
                     sz >= (64ull << 20);
    if (hot && WantLog(g_io_lines, kCapIo)) {
      LogInfo("ftrace map      m=%p size=%llu file=\"%s\"", m, sz,
              src != nullptr ? src : "?");
    }
  }
  return m;
}

LPVOID WINAPI DetourMapViewOfFile(HANDLE m, DWORD access, DWORD high, DWORD low, SIZE_T count) {
  MapViewOfFileFn fn = reinterpret_cast<MapViewOfFileFn>(g_mapview_tramp);
  Scope scope(g_depth_mapview);
  LPVOID p = fn(m, access, high, low, count);
  if (scope.outer) {
    const unsigned long long off = (static_cast<unsigned long long>(high) << 32) | low;
    LogView("mapview", p, off, static_cast<std::size_t>(count), NameOfMapping(m));
  }
  return p;
}

LPVOID WINAPI DetourMapViewOfFileEx(HANDLE m, DWORD access, DWORD high, DWORD low, SIZE_T count,
                                    LPVOID base) {
  MapViewOfFileExFn fn = reinterpret_cast<MapViewOfFileExFn>(g_mapviewex_tramp);
  Scope scope(g_depth_mapviewex);
  LPVOID p = fn(m, access, high, low, count, base);
  if (scope.outer) {
    const unsigned long long off = (static_cast<unsigned long long>(high) << 32) | low;
    LogView("mapviewex", p, off, static_cast<std::size_t>(count), NameOfMapping(m));
  }
  return p;
}

// ntdll path: the engine can section a file directly, bypassing every Win32
// file/mapping entry point. NtCreateSection says which file a section belongs
// to; NtMapViewOfSection says where those bytes landed.
long NTAPI DetourNtCreateSection(PHANDLE section, ULONG access, PVOID attrs,
                                 PLARGE_INTEGER maxsize, ULONG pageprot, ULONG alloc,
                                 HANDLE file) {
  NtCreateSectionFn fn = reinterpret_cast<NtCreateSectionFn>(g_ntcreatesection_tramp);
  Scope scope(g_depth_ntcreatesection);
  const long st = fn(section, access, attrs, maxsize, pageprot, alloc, file);
  if (scope.outer && st >= 0 && file != nullptr && file != INVALID_HANDLE_VALUE) {
    char fb[kNameCap];
    fb[0] = '\0';
    if (ResolveHandlePath(file, fb, sizeof(fb)) && !SystemNoise(fb)) {
      if (section != nullptr && IsReadable(section, sizeof(HANDLE))) TrackSection(*section, fb);
      const long long sz = maxsize != nullptr ? static_cast<long long>(maxsize->QuadPart) : 0;
      const bool hot = Interesting(fb) || HasCI(fb, "bigfile") || HasCI(fb, ".dat") ||
                       HasCI(fb, ".d0") || HasCI(fb, ".d1") || HasCI(fb, ".d2") ||
                       sz >= (64ll << 20);
      if (hot && WantLog(g_io_lines, kCapIo)) {
        LogInfo("ftrace ntsect     section=%p size=%lld file=\"%s\"",
                section != nullptr ? *section : nullptr, sz, fb);
      }
    }
  }
  return st;
}

long NTAPI DetourNtMapViewOfSection(HANDLE section, HANDLE proc, PVOID* base, ULONG_PTR zero,
                                    SIZE_T commit, PLARGE_INTEGER off, PSIZE_T viewsize,
                                    ULONG inherit, ULONG alloc, ULONG prot) {
  NtMapViewOfSectionFn fn = reinterpret_cast<NtMapViewOfSectionFn>(g_ntmapview_tramp);
  Scope scope(g_depth_ntmapview);
  const long st = fn(section, proc, base, zero, commit, off, viewsize, inherit, alloc, prot);
  if (scope.outer && st >= 0 && base != nullptr && IsReadable(base, sizeof(PVOID))) {
    const unsigned long long o =
        (off != nullptr && IsReadable(off, sizeof(LARGE_INTEGER)))
            ? static_cast<unsigned long long>(off->QuadPart)
            : 0ull;
    const std::size_t sz = (viewsize != nullptr && IsReadable(viewsize, sizeof(SIZE_T)))
                               ? static_cast<std::size_t>(*viewsize)
                               : 0u;
    LogView("ntmap", *base, o, sz, NameOfSection(section));
  }
  return st;
}

}  // extern "C"

// ntdll detours: the engine's own reads may bypass the kernel32/KernelBase
// ReadFile path entirely (runs #2-#4 saw none), so observe the NT layer too.
extern "C" {

long NTAPI DetourNtReadFile(HANDLE fh, HANDLE ev, PVOID apc, PVOID apcctx, PVOID iosb, PVOID buf,
                            ULONG len, PLARGE_INTEGER off, PULONG key) {
  NtReadFileFn fn = reinterpret_cast<NtReadFileFn>(g_ntreadfile_tramp);
  Scope scope(g_depth_ntreadfile);
  const char* name = NameOfHandle(fh);
  const long st = fn(fh, ev, apc, apcctx, iosb, buf, len, off, key);
  // NtReadFile is called by ReadFile itself; skip the nested frame.
  if (scope.outer && g_depth_readfile == 0 && len >= 0x1000 &&
      WantLog(g_nt_lines, kCapIo)) {
    const long long o = (off != nullptr && IsReadable(off, sizeof(LARGE_INTEGER)))
                            ? static_cast<long long>(off->QuadPart)
                            : -1;
    LogInfo("ftrace ntread   h=%p len=%lu off=%lld st=0x%x file=\"%s\"", fh, len, o,
            static_cast<unsigned>(st), name != nullptr ? name : "?");
  }
  return st;
}

long NTAPI DetourNtCreateFile(PHANDLE out, ULONG access, NtObjectAttributes* oa, PVOID iosb,
                              PLARGE_INTEGER alloc, ULONG attrs, ULONG share, ULONG disp,
                              ULONG opts, PVOID ea, ULONG ealen) {
  NtCreateFileFn fn = reinterpret_cast<NtCreateFileFn>(g_ntcreatefile_tramp);
  Scope scope(g_depth_ntcreatefile);
  const long st = fn(out, access, oa, iosb, alloc, attrs, share, disp, opts, ea, ealen);
  if (scope.outer && g_depth_createfilew == 0 && g_depth_createfilea == 0 && oa != nullptr &&
      IsReadable(oa, sizeof(NtObjectAttributes)) && oa->ObjectName != nullptr &&
      IsReadable(oa->ObjectName, sizeof(NtUnicodeString)) && oa->ObjectName->Buffer != nullptr &&
      IsReadable(oa->ObjectName->Buffer, sizeof(wchar_t))) {
    char nb[kNameCap];
    WideToNarrow(oa->ObjectName->Buffer, nb, sizeof(nb));
    if (nb[0] != '\0' && !OwnNoise(nb) && !SystemNoise(nb) && st == 0 &&
        WantLog(g_nt_lines, kCapIo)) {
      LogInfo("ftrace ntopen   h=%p file=\"%s\"", out != nullptr ? *out : nullptr, nb);
    }
  }
  return st;
}

}  // extern "C"

bool InstallBigfileTrace(const Runtime& rt) {
  if (rt.base == 0) {
    LogWarn("ftrace: no module base; probe not installed.");
    return false;
  }
  const HMODULE k32 = GetModuleHandleA("kernel32.dll");
  const HMODULE kbase = GetModuleHandleA("KernelBase.dll");

  g_enabled.store(true, std::memory_order_relaxed);
  g_subst_enabled.store(ConfigGetBool("bigfile_subst", "DBH_BIGFILE_SUBST", false),
                        std::memory_order_relaxed);
  LogInfo("ftrace: substitution %s (bigfile_subst)",
          g_subst_enabled.load(std::memory_order_relaxed) ? "ARMED" : "plan-only");

  struct Target {
    const char* tag;
    const char* fn;
    void* detour;
    void** tramp;
  };
  const Target targets[] = {
      {"ftrace_createfilew", "CreateFileW", reinterpret_cast<void*>(&DetourCreateFileW),
       &g_createfilew_tramp},
      {"ftrace_createfilea", "CreateFileA", reinterpret_cast<void*>(&DetourCreateFileA),
       &g_createfilea_tramp},
      {"ftrace_findfirstw", "FindFirstFileW", reinterpret_cast<void*>(&DetourFindFirstFileW),
       &g_findfirstw_tramp},
      {"ftrace_findfirsta", "FindFirstFileA", reinterpret_cast<void*>(&DetourFindFirstFileA),
       &g_findfirsta_tramp},
      {"ftrace_setfilepointerex", "SetFilePointerEx",
       reinterpret_cast<void*>(&DetourSetFilePointerEx), &g_setfpex_tramp},
      {"ftrace_readfile", "ReadFile", reinterpret_cast<void*>(&DetourReadFile),
       &g_readfile_tramp},
      {"ftrace_createfilemappingw", "CreateFileMappingW",
       reinterpret_cast<void*>(&DetourCreateFileMappingW), &g_mappingw_tramp},
      {"ftrace_mapviewoffile", "MapViewOfFile", reinterpret_cast<void*>(&DetourMapViewOfFile),
       &g_mapview_tramp},
      {"ftrace_mapviewoffileex", "MapViewOfFileEx",
       reinterpret_cast<void*>(&DetourMapViewOfFileEx), &g_mapviewex_tramp},
  };

  bool all = true;
  for (const Target& t : targets) {
    // Prefer the KernelBase implementation: kernel32's CreateFileW/ReadFile are
    // forwarders to it, so a hook there catches both the game's own IAT calls and
    // the ucrt/mfc wrappers that bind KernelBase directly. Fall back to the game's
    // import-table address, then the kernel32 export.
    void* addr = kbase != nullptr ? reinterpret_cast<void*>(GetProcAddress(kbase, t.fn)) : nullptr;
    const char* how = "kbase";
    if (addr == nullptr) {
      addr = IatResolve(rt.base, "KERNEL32.dll", t.fn);
      how = "iat";
    }
    if (addr == nullptr) {
      addr = k32 != nullptr ? reinterpret_cast<void*>(GetProcAddress(k32, t.fn)) : nullptr;
      how = "k32";
    }
    if (addr == nullptr) {
      LogWarn("ftrace: '%s' unresolved.", t.tag);
      all = false;
      continue;
    }
    const void* k32a =
        k32 != nullptr ? reinterpret_cast<void*>(GetProcAddress(k32, t.fn)) : nullptr;
    if (!HookInstall(t.tag, kHookBigfileTrace, addr, t.detour, t.tramp)) {
      LogWarn("ftrace: '%s' detour failed: %s", t.tag, LastHookError());
      all = false;
    } else {
      LogInfo("ftrace: '%s' via %s @ %p (kernel32 export %p)", t.tag, how, addr, k32a);
    }
  }

  const void* ctor_site = reinterpret_cast<void*>(rt.base + kRvaStreamCtor);
  if (!HookInstall("ftrace_stream_ctor", kHookBigfileTrace, const_cast<void*>(ctor_site),
                   reinterpret_cast<void*>(&DetourStreamCtor), &g_ctor_tramp)) {
    LogWarn("ftrace: 'ftrace_stream_ctor' detour failed: %s", LastHookError());
    all = false;
  } else {
    LogInfo("ftrace: 'ftrace_stream_ctor' @ %p", ctor_site);
  }

  LogInfo("ftrace: enabled - open the in-game Options menu (VIDEO tab) so the options "
          "resource is streamed, then quit normally so the log is flushed.");

  // NT layer: the engine's reads may never reach ReadFile (runs #2-#4).
  const HMODULE ntdll = GetModuleHandleA("ntdll.dll");
  struct NtTarget {
    const char* tag;
    const char* fn;
    void* detour;
    void** tramp;
  };
  const NtTarget nt_targets[] = {
      {"ftrace_ntreadfile", "NtReadFile", reinterpret_cast<void*>(&DetourNtReadFile),
       &g_ntreadfile_tramp},
      {"ftrace_ntcreatefile", "NtCreateFile", reinterpret_cast<void*>(&DetourNtCreateFile),
       &g_ntcreatefile_tramp},
      {"ftrace_ntcreatesection", "NtCreateSection",
       reinterpret_cast<void*>(&DetourNtCreateSection), &g_ntcreatesection_tramp},
      {"ftrace_ntmapview", "NtMapViewOfSection",
       reinterpret_cast<void*>(&DetourNtMapViewOfSection), &g_ntmapview_tramp},
  };
  for (const NtTarget& t : nt_targets) {
    void* addr = ntdll != nullptr ? reinterpret_cast<void*>(GetProcAddress(ntdll, t.fn)) : nullptr;
    if (addr == nullptr) {
      LogWarn("ftrace: '%s' unresolved (ntdll).", t.tag);
      all = false;
      continue;
    }
    if (!HookInstall(t.tag, kHookBigfileTrace, addr, t.detour, t.tramp)) {
      LogWarn("ftrace: '%s' detour failed: %s", t.tag, LastHookError());
      all = false;
    } else {
      LogInfo("ftrace: '%s' via ntdll @ %p", t.tag, addr);
    }
  }

  ScanMappings("install");
  ScanHandles("install");
  HANDLE scan = CreateThread(nullptr, 0, &MemScanThread, nullptr, 0, nullptr);
  if (scan != nullptr) {
    LogInfo("ftrace memscan  thread created");
    CloseHandle(scan);
  } else {
    LogWarn("ftrace memscan  thread create failed: %lu", GetLastError());
  }
  return all;
}

void LogBigfileTraceSummary() {
  if (!g_enabled.load(std::memory_order_relaxed)) return;
  LogInfo("ftrace: summary open=%llu find=%llu io=%llu ctor=%llu nt=%llu",
          static_cast<unsigned long long>(g_open_lines.load(std::memory_order_relaxed)),
          static_cast<unsigned long long>(g_find_lines.load(std::memory_order_relaxed)),
          static_cast<unsigned long long>(g_io_lines.load(std::memory_order_relaxed)),
          static_cast<unsigned long long>(g_ctor_lines.load(std::memory_order_relaxed)),
          static_cast<unsigned long long>(g_nt_lines.load(std::memory_order_relaxed)));
}

}  // namespace dbh
