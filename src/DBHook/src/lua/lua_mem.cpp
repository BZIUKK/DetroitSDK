// DBH.Mem: the read/write primitives and the C closures behind them.
//
// Addresses travel as lightuserdata because the engine's lua_Number is a 4-byte
// float. Every access validates the range first, so a stale pointer returns nil
// instead of faulting the game.
#include "lua_internal.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "log.h"
#include "process_util.h"
#include "runtime.h"

namespace dbh {

// --- DBH.Mem -----------------------------------------------------------------
// The camera system is reached through Lua userdata wrappers, so a mod that
// wants to follow an engine pointer needs a read primitive. The engine's
// lua_Number is a 4-byte float (lua_abi.h), so addresses travel as lightuserdata
// values: Lua compares those by identity, and 48-bit values survive unchanged.
// Numbers are only used for small offsets, flags and floats. Every read checks
// the range first (FreshReadable, not the cached probe) so a stale or recycled
// pointer returns nil instead of faulting the game.
//
// Nothing here writes unless the mod asks: writes stay behind vtable validation
// and a fresh readability check, because the camera node is a heap object whose
// address changes between scene loads.
// Reads `len` bytes from a validated range. False when any byte is unmapped.
bool LuaMemRead(std::uintptr_t addr, void* dst, std::size_t len) {
  if (addr == 0 || len == 0) return false;
  // ReadProcessMemory, not a VirtualQuery+memcpy pair: the query cannot pin the
  // region, so a concurrent unmap between the two would fault the game.
  SIZE_T got = 0;
  return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(addr), dst, len,
                           &got) &&
         got == len;
}

// Writes `len` bytes into a validated readable range, lifting the page
// protection for the duration of the copy. The readability check runs first so
// a stale pointer fails here instead of faulting; only ranges the game already
// maps can be touched, and the original protection is put back afterwards.
// Preserves execute permission if the page was executable.
bool LuaMemWrite(std::uintptr_t addr, const void* src, std::size_t len) {
  if (addr == 0 || len == 0 || len > 64) return false;
  if (addr > ~std::uintptr_t{0} - len) return false;
  if (!FreshReadable(addr, len)) return false;
  const std::uintptr_t end = addr + len;
  struct PageGuard {
    void* base;
    SIZE_T size;
    DWORD prot;
  };
  PageGuard pages[4];
  int page_count = 0;
  // A short write can still straddle a page boundary (or two adjacent regions
  // with different protections). Lift and restore each chunk independently so
  // the second page's original protection is not replaced by the first's.
  for (std::uintptr_t cur = addr; cur < end;) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(cur), &mbi, sizeof(mbi)) != sizeof(mbi)) {
      return false;
    }
    if (mbi.State != MEM_COMMIT || mbi.RegionSize == 0) return false;
    const std::uintptr_t region_end =
        reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    if (region_end <= cur) return false;
    const std::uintptr_t chunk_end = (region_end < end) ? region_end : end;
    if (page_count >= static_cast<int>(sizeof(pages) / sizeof(pages[0]))) return false;
    DWORD new_protect = PAGE_READWRITE;
    if ((mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                        PAGE_EXECUTE_WRITECOPY)) != 0) {
      new_protect = PAGE_EXECUTE_READWRITE;
    }
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(cur), chunk_end - cur, new_protect, &old)) {
      for (int i = page_count - 1; i >= 0; --i) {
        DWORD ignored = 0;
        VirtualProtect(pages[i].base, pages[i].size, pages[i].prot, &ignored);
      }
      return false;
    }
    pages[page_count++] = PageGuard{reinterpret_cast<void*>(cur), chunk_end - cur, old};
    cur = chunk_end;
  }
  // WriteProcessMemory, like the read path: a memcpy here could fault if the
  // page is unmapped between the protection change and the copy.
  SIZE_T wrote = 0;
  const bool ok = WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(addr), src, len,
                                     &wrote) &&
                  wrote == len;
  for (int i = page_count - 1; i >= 0; --i) {
    DWORD ignored = 0;
    VirtualProtect(pages[i].base, pages[i].size, pages[i].prot, &ignored);
  }
  return ok;
}
// DBH.Mem.Base() -> module base as lightuserdata.
int LuaMemBaseImpl(void* L) {
  const std::uintptr_t base = GetRuntime().base;
  return LuaPushPtrOrNil(L, base) ? 1 : 0;
}

// DBH.Mem.Ptr(value) -> lightuserdata for a userdata argument, nil otherwise.
// Works on both kinds: a light userdata is the pointer itself, a full userdata
// resolves to its block address (the value `tostring` prints).
int LuaMemPtr(void* L) {
  std::uintptr_t p = 0;
  if (!LuaArgPtr(L, 1, p)) return LuaPushNil(L) ? 1 : 0;
  return LuaPushPtrOrNil(L, p) ? 1 : 0;
}

// DBH.Mem.Add(ptr, bytes) -> new pointer (negative offsets allowed).
int LuaMemAdd(void* L) {
  std::uintptr_t p = 0;
  float off = 0.0f;
  if (!LuaArgPtr(L, 1, p) || !LuaArgNum(L, 2, off)) return LuaPushNil(L) ? 1 : 0;
  return LuaPushPtrOrNil(L, p + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(off)))
             ? 1
             : 0;
}

// DBH.Mem.Diff(a, b) -> a - b (small offsets only; the float return limits it).
int LuaMemDiff(void* L) {
  std::uintptr_t a = 0, b = 0;
  if (!LuaArgPtr(L, 1, a) || !LuaArgPtr(L, 2, b)) return LuaPushNil(L) ? 1 : 0;
  const auto d = static_cast<double>(static_cast<std::intptr_t>(a - b));
  return LuaPushNumber(L, static_cast<float>(d)) ? 1 : 0;
}

int LuaMemInModule(void* L) {
  std::uintptr_t p = 0;
  if (!LuaArgPtr(L, 1, p)) return LuaPushBool(L, false) ? 1 : 0;
  const Runtime& rt = GetRuntime();
  if (rt.base == 0 || rt.image_size == 0) return LuaPushBool(L, false) ? 1 : 0;
  return LuaPushBool(L, p >= rt.base && p < rt.base + rt.image_size) ? 1 : 0;
}

// DBH.Mem.Valid(ptr[, len]) -> true when [ptr, ptr+len) is committed and
// readable. Discovery code otherwise has to infer liveness from a failed read;
// asking directly keeps the intent explicit and does not depend on the first
// field being non-zero.
int LuaMemValid(void* L) {
  std::uintptr_t p = 0;
  float lenf = 1.0f;
  if (!LuaArgPtr(L, 1, p)) return LuaPushBool(L, false) ? 1 : 0;
  LuaArgNum(L, 2, lenf);
  int len = static_cast<int>(lenf);
  if (len <= 0) len = 1;
  if (len > 4096) len = 4096;
  return LuaPushBool(L, FreshReadable(p, static_cast<std::size_t>(len))) ? 1 : 0;
}

// DBH.Mem.At(rva) -> Base() + rva. Module-relative data (a dev flag, a vtable)
// is normally written as an RVA, and this keeps the addition in one place.
int LuaMemAt(void* L) {
  std::uintptr_t rva = 0;
  if (!LuaArgPtr(L, 1, rva)) return LuaPushNil(L) ? 1 : 0;
  const std::uintptr_t base = GetRuntime().base;
  if (base == 0) return LuaPushNil(L) ? 1 : 0;
  return LuaPushPtrOrNil(L, base + rva) ? 1 : 0;
}

// Shared "(ptr, offset)" pair for the *At readers. Offsets are small and arrive
// as lua_Number, so they are widened through a signed integer to allow the
// negative offsets that walking a parent pointer needs.
bool LuaArgPtrOff(void* L, std::uintptr_t& out) {
  std::uintptr_t p = 0;
  float off = 0.0f;
  if (!LuaArgPtr(L, 1, p)) return false;
  LuaArgNum(L, 2, off);
  out = p + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(off));
  return out != 0;
}

int LuaMemReadU64At(void* L) {
  std::uintptr_t p = 0;
  std::uintptr_t v = 0;
  if (!LuaArgPtrOff(L, p) || !LuaMemRead(p, &v, sizeof(v))) return LuaPushNil(L) ? 1 : 0;
  return LuaPushPtrOrNil(L, v) ? 1 : 0;
}

int LuaMemReadF32At(void* L) {
  std::uintptr_t p = 0;
  float v = 0.0f;
  if (!LuaArgPtrOff(L, p) || !LuaMemRead(p, &v, sizeof(v))) return LuaPushNil(L) ? 1 : 0;
  return LuaPushNumber(L, v) ? 1 : 0;
}

// DBH.Mem.ScanQword(start, len, value[, step]) -> first address holding `value`
// inside a caller-bounded range, or nil. FindVtable walks the whole heap; a
// discovery pass usually knows roughly where to look, so this charges exactly
// the range it is given (capped at 64 MB) and skips unmapped holes instead of
// failing on them.
int LuaMemScanQword(void* L) {
  std::uintptr_t start = 0;
  std::uintptr_t target = 0;
  float lenf = 0.0f;
  float stepf = 8.0f;
  if (!LuaArgPtr(L, 1, start) || !LuaArgPtr(L, 3, target)) return LuaPushNil(L) ? 1 : 0;
  LuaArgNum(L, 2, lenf);
  LuaArgNum(L, 4, stepf);
  if (start < 0x10000 || target == 0 || lenf <= 0.0f) return LuaPushNil(L) ? 1 : 0;

  std::uintptr_t len = static_cast<std::uintptr_t>(lenf);
  const std::uintptr_t kCap = 64ull * 1024ull * 1024ull;
  if (len > kCap) len = kCap;
  if (start > ~std::uintptr_t{0} - len) return LuaPushNil(L) ? 1 : 0;
  int step = static_cast<int>(stepf);
  if (step < 1) step = 1;
  if (step > 4096) step = 4096;

  const std::uintptr_t end = start + len;
  std::uint8_t buf[4096];
  std::uintptr_t at = start;
  while (at < end) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(at), &mbi, sizeof(mbi)) != sizeof(mbi)) break;
    const std::uintptr_t region_end =
        reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    const bool usable = mbi.State == MEM_COMMIT &&
                        (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0;
    if (!usable) {
      at = (region_end > at) ? region_end : (at + 0x1000);
      continue;
    }
    const std::uintptr_t limit = (region_end < end) ? region_end : end;
    while (at < limit) {
      const std::size_t room =
          static_cast<std::size_t>(((limit - at) < sizeof(buf)) ? (limit - at) : sizeof(buf));
            // ReadProcessMemory returns false if the page is unmapped after the
      // VirtualQuery above (the query is only a hint; it cannot pin the region).
      SIZE_T got = 0;
      if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(at), buf, room,
                             &got) ||
          got != room) {
        at += room;
        continue;
      }
      // Start at the first 8-byte-aligned slot so an unaligned caller start does
      // not silently skip every aligned qword.
      for (std::size_t off = static_cast<std::size_t>((8 - (at & 7)) & 7);
           off + 8 <= room; off += static_cast<std::size_t>(step)) {
        std::uint64_t v = 0;
        std::memcpy(&v, buf + off, sizeof(v));
        if (v == static_cast<std::uint64_t>(target)) {
          return LuaPushLightUserdata(L, at + off) ? 1 : 0;
        }
      }
      at += room;
    }
    at = (region_end > at) ? region_end : (at + 0x1000);
  }
  return LuaPushNil(L) ? 1 : 0;
}

int LuaMemReadU8(void* L) {
  std::uintptr_t p = 0;
  std::uint8_t v = 0;
  if (!LuaArgPtr(L, 1, p) || !LuaMemRead(p, &v, sizeof(v))) return LuaPushNil(L) ? 1 : 0;
  return LuaPushNumber(L, static_cast<float>(v)) ? 1 : 0;
}

int LuaMemReadU32(void* L) {
  std::uintptr_t p = 0;
  std::uint32_t v = 0;
  if (!LuaArgPtr(L, 1, p) || !LuaMemRead(p, &v, sizeof(v))) return LuaPushNil(L) ? 1 : 0;
  return LuaPushNumber(L, static_cast<float>(v)) ? 1 : 0;
}

// 64-bit values are returned as lightuserdata so no bit is lost to the float
// lua_Number; compare against DBH.Mem.Add(DBH.Mem.Base(), rva) instead of a
// number. Zero reads as nil.
int LuaMemReadU64(void* L) {
  std::uintptr_t p = 0;
  std::uintptr_t v = 0;
  if (!LuaArgPtr(L, 1, p) || !LuaMemRead(p, &v, sizeof(v))) return LuaPushNil(L) ? 1 : 0;
  return LuaPushPtrOrNil(L, v) ? 1 : 0;
}

int LuaMemReadF32(void* L) {
  std::uintptr_t p = 0;
  float v = 0.0f;
  if (!LuaArgPtr(L, 1, p) || !LuaMemRead(p, &v, sizeof(v))) return LuaPushNil(L) ? 1 : 0;
  return LuaPushNumber(L, v) ? 1 : 0;
}

// DBH.Mem.ReadF32s(ptr, n) -> n floats as multiple returns, capped at 16 so the
// C function never needs more than LUA_MINSTACK (20) free slots.
int LuaMemReadF32s(void* L) {
  std::uintptr_t p = 0;
  float nf = 0.0f;
  if (!LuaArgPtr(L, 1, p) || !LuaArgNum(L, 2, nf)) return 0;
  int n = static_cast<int>(nf);
  if (n <= 0) return 0;
  if (n > 16) n = 16;
  float vals[16] = {0};
  if (!LuaMemRead(p, vals, static_cast<std::size_t>(n) * sizeof(float))) return 0;
  for (int i = 0; i < n; ++i) {
    if (!LuaPushNumber(L, vals[i])) return i;
  }
  return n;
}

// DBH.Mem.WriteU8(ptr, value) -> true|false.
int LuaMemWriteU8(void* L) {
  std::uintptr_t p = 0;
  float v = 0.0f;
  if (!LuaArgPtr(L, 1, p) || !LuaArgNum(L, 2, v)) return LuaPushBool(L, false) ? 1 : 0;
  const std::uint8_t b = static_cast<std::uint8_t>(static_cast<std::uint32_t>(v));
  const bool ok = LuaMemWrite(p, &b, sizeof(b));
  if (!ok) LogWarn("[mem] WriteU8 failed at %p", reinterpret_cast<void*>(p));
  return LuaPushBool(L, ok) ? 1 : 0;
}

// DBH.Mem.WriteU32(ptr, value) -> true|false.
int LuaMemWriteU32(void* L) {
  std::uintptr_t p = 0;
  float v = 0.0f;
  if (!LuaArgPtr(L, 1, p) || !LuaArgNum(L, 2, v)) return LuaPushBool(L, false) ? 1 : 0;
  const std::uint32_t d = static_cast<std::uint32_t>(v);
  const bool ok = LuaMemWrite(p, &d, sizeof(d));
  if (!ok) LogWarn("[mem] WriteU32 failed at %p", reinterpret_cast<void*>(p));
  return LuaPushBool(L, ok) ? 1 : 0;
}

// DBH.Mem.WriteF32(ptr, value) -> true|false.
int LuaMemWriteF32(void* L) {
  std::uintptr_t p = 0;
  float v = 0.0f;
  if (!LuaArgPtr(L, 1, p) || !LuaArgNum(L, 2, v)) return LuaPushBool(L, false) ? 1 : 0;
  const bool ok = LuaMemWrite(p, &v, sizeof(v));
  if (!ok) LogWarn("[mem] WriteF32 failed at %p", reinterpret_cast<void*>(p));
  return LuaPushBool(L, ok) ? 1 : 0;
}

// DBH.Mem.WriteF32s(ptr, v1..v16) -> true|false. One call per matrix so a frame
// never leaves a half-written state: either the whole range is copied or the
// check fails before the first byte.
int LuaMemWriteF32s(void* L) {
  std::uintptr_t p = 0;
  if (!LuaArgPtr(L, 1, p)) return LuaPushBool(L, false) ? 1 : 0;
  int n = LuaArgCount(L) - 1;
  if (n <= 0) return LuaPushBool(L, false) ? 1 : 0;
  if (n > 16) n = 16;
  float vals[16] = {0};
  for (int i = 0; i < n; ++i) {
    if (!LuaArgNum(L, 2 + i, vals[i])) return LuaPushBool(L, false) ? 1 : 0;
  }
  const bool ok = LuaMemWrite(p, vals, static_cast<std::size_t>(n) * sizeof(float));
  if (!ok) LogWarn("[mem] WriteF32s(%d) failed at %p", n, reinterpret_cast<void*>(p));
  return LuaPushBool(L, ok) ? 1 : 0;
}

// DBH.Mem.FindVtable(address|rva, max[, hint, radius]) -> every committed
// private-heap object whose first qword is that address.
//
// The camera work needed to reach a native engine object from a Lua userdata
// wrapper whose undocumented layout can change between builds. Rather than
// guess the wrapper chain, find the object by its vtable: every engine object
// starts with a pointer into the module's read-only data, and the module is
// pinned, so `base + rva` is an exact 64-bit value that a fresh scene load
// reproduces. Only MEM_PRIVATE regions are searched: the module itself is
// MEM_IMAGE and holds relocated copies of that pointer in .data/.rdata, which
// would otherwise swamp the results with false positives.
//
// `hint`/`radius` narrow the walk to one heap neighbourhood. A hint is a
// pointer observed in the same session (a userdata payload, a field of the
// object), and the engine's own allocations cluster near each other, so a
// 256 MB window usually finds the object in well under a second. Without a
// hint the whole address space is walked with a byte budget instead.
//
// Reads go through ReadProcessMemory so a region that is freed mid-walk
// returns false instead of faulting the game. Results are returned as
// lightuserdata (multiple returns) because lua_Number is a 4-byte float.
int LuaMemFindVtable(void* L) {
  std::uintptr_t target = 0;
  float maxf = 8.0f;
  std::uintptr_t hint = 0;
  float radiusf = 0.0f;
  if (!LuaArgPtr(L, 1, target)) return 0;
  if (!LuaArgNum(L, 2, maxf)) return 0;
  LuaArgPtr(L, 3, hint);
  LuaArgNum(L, 4, radiusf);

  const Runtime& rt = GetRuntime();
  if (rt.base == 0 || rt.image_size == 0) return 0;
  // A value below the image size is an RVA, unless it already lands inside the
  // module's absolute range. Comparing against image_size keeps a heap pointer
  // that happens to sit below the module base from being mistaken for an RVA.
  if (target != 0 && target < rt.image_size &&
      !(target >= rt.base && target - rt.base < rt.image_size)) {
    target += rt.base;
  }
  if (target == 0) return 0;

  int max = static_cast<int>(maxf);
  if (max <= 0) return 0;
  if (max > 16) max = 16;

  SYSTEM_INFO si;
  GetSystemInfo(&si);
  const std::uintptr_t lo = reinterpret_cast<std::uintptr_t>(si.lpMinimumApplicationAddress);
  const std::uintptr_t hi = reinterpret_cast<std::uintptr_t>(si.lpMaximumApplicationAddress);

  std::uintptr_t walk = lo;
  std::uintptr_t walk_end = hi;
  bool bounded = false;
  if (hint != 0 && radiusf > 0.0f) {
    const std::uintptr_t radius =
        static_cast<std::uintptr_t>(static_cast<std::intptr_t>(radiusf));
    walk = (hint > radius) ? (hint - radius) : lo;
    walk_end = (hint + radius < hi) ? (hint + radius) : hi;
    if (walk < lo) walk = lo;
    if (walk_end > hi) walk_end = hi;
    bounded = true;
  }

  // Without a hint, cap the total read so a huge working set cannot stall the
  // frame; the caller can pass a hint (or several) to search elsewhere.
  std::uint64_t budget = bounded ? 0 : (std::uint64_t{6} << 30);

  const DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                         PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;

  const std::size_t kChunk = 1u << 20;
  std::vector<unsigned char> buf(kChunk);

  std::uintptr_t out[16] = {0};
  int count = 0;
  const std::uint64_t started = GetTickCount64();
  std::uint64_t scanned = 0;

  while (walk < walk_end && count < max) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(reinterpret_cast<LPCVOID>(walk), &mbi, sizeof(mbi)) != sizeof(mbi)) {
      walk += si.dwPageSize;
      continue;
    }
    const std::uintptr_t region_end =
        reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    const bool usable = mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE &&
                        (mbi.Protect & readable) != 0 &&
                        (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) == 0;
    if (!usable) {
      walk = (region_end > walk) ? region_end : (walk + si.dwPageSize);
      continue;
    }

    for (std::uintptr_t at = walk; at < region_end && count < max;) {
      const std::size_t room =
          static_cast<std::size_t>(((region_end - at) < kChunk) ? (region_end - at) : kChunk);
      if (!bounded && scanned >= budget) break;
      SIZE_T got = 0;
      if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(at), buf.data(),
                             room, &got) ||
          got != room) {
        at += room;
        continue;
      }
      scanned += room;
      // Compare 8-byte aligned slots. The chunk start is aligned to 8 bytes by
      // rounding down; a slot that straddles the previous chunk is skipped (the
      // previous chunk already tested it).
      std::size_t off = static_cast<std::size_t>((8 - (at & 7)) & 7);
      for (; off + 8 <= room; off += 8) {
        std::uintptr_t v = 0;
        std::memcpy(&v, buf.data() + off, sizeof(v));
        if (v != target) continue;
        out[count++] = at + off;
        if (count >= max) break;
      }
      at += room;
    }
    if (!bounded && scanned >= budget) break;
    walk = (region_end > walk) ? region_end : (walk + si.dwPageSize);
  }

  LogInfo("[mem] FindVtable target=%p hint=%p radius=%.0f hits=%d scanned=%lluMB in %llums",
           reinterpret_cast<void*>(target), reinterpret_cast<void*>(hint),
           static_cast<double>(radiusf), count,
           static_cast<unsigned long long>(scanned >> 20),
           static_cast<unsigned long long>(GetTickCount64() - started));

  for (int i = 0; i < count; ++i) {
    if (!LuaPushLightUserdata(L, out[i])) return i;
  }
  return count;
}

}  // namespace dbh
