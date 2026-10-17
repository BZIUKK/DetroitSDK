#include "dbhsdk/aob.h"

#include <cstring>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace dbhsdk {
namespace {

bool HexVal(char c, std::uint8_t& out) {
  if (c >= '0' && c <= '9') {
    out = static_cast<std::uint8_t>(c - '0');
    return true;
  }
  if (c >= 'a' && c <= 'f') {
    out = static_cast<std::uint8_t>(c - 'a' + 10);
    return true;
  }
  if (c >= 'A' && c <= 'F') {
    out = static_cast<std::uint8_t>(c - 'A' + 10);
    return true;
  }
  return false;
}

}  // namespace

bool ParseBytePattern(const char* text, BytePattern& out) {
  out = BytePattern{};
  if (text == nullptr) return false;

  const char* p = text;
  while (*p != '\0') {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
    if (*p == '\0') break;

    // Token boundaries: read up to the next separator.
    const char* start = p;
    while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') ++p;
    const std::size_t len = static_cast<std::size_t>(p - start);

    if (len == 2 && start[0] == '?' && start[1] == '?') {
      out.bytes.push_back(0);
      out.mask.push_back(0);
      continue;
    }
    if (len == 1 && (start[0] == '?' || start[0] == '*')) {
      out.bytes.push_back(0);
      out.mask.push_back(0);
      continue;
    }
    if (len == 2 && start[0] == '*' && start[1] == '*') {
      out.bytes.push_back(0);
      out.mask.push_back(0);
      continue;
    }
    if (len != 2) return false;

    std::uint8_t hi = 0;
    std::uint8_t lo = 0;
    if (!HexVal(start[0], hi) || !HexVal(start[1], lo)) return false;
    out.bytes.push_back(static_cast<std::uint8_t>((hi << 4) | lo));
    out.mask.push_back(1);
  }

  if (out.bytes.empty()) return false;

  // First required byte is the scan anchor.
  for (std::size_t i = 0; i < out.mask.size(); ++i) {
    if (out.mask[i] != 0) {
      out.anchor = i;
      break;
    }
  }
  return out.valid();
}

std::vector<std::uintptr_t> ScanRange(const std::uint8_t* data, std::size_t size,
                                      std::uintptr_t range_base, const BytePattern& p,
                                      std::size_t max_matches) {
  std::vector<std::uintptr_t> hits;
  if (!p.valid() || data == nullptr || max_matches == 0) return hits;

  const std::size_t m = p.size();
  if (size < m) return hits;

  const std::uint8_t anchor_byte = p.bytes[p.anchor];
  const std::uint8_t* const end = data + size;
  const std::uint8_t* cur = data;

  while (cur < end) {
    const std::uint8_t* found = static_cast<const std::uint8_t*>(
        std::memchr(cur, anchor_byte, static_cast<std::size_t>(end - cur)));
    if (found == nullptr) break;

    // Candidate start = found - anchor index.
    if (found >= data + p.anchor) {
      const std::uint8_t* cand = found - p.anchor;
      if (cand + m <= end) {
        bool ok = true;
        for (std::size_t i = 0; i < m; ++i) {
          if (p.mask[i] != 0 && cand[i] != p.bytes[i]) {
            ok = false;
            break;
          }
        }
        if (ok) {
          hits.push_back(range_base + static_cast<std::uintptr_t>(cand - data));
          if (hits.size() >= max_matches) return hits;
        }
      }
    }
    cur = found + 1;
  }
  return hits;
}

#if defined(_WIN32)

std::size_t ModuleImageSize(std::uintptr_t module_base) {
  if (module_base == 0) return 0;
  const auto* base = reinterpret_cast<const std::uint8_t*>(module_base);

  // Bounds-check the PE headers against a readable region before dereferencing.
  MEMORY_BASIC_INFORMATION mbi{};
  if (VirtualQuery(base, &mbi, sizeof(mbi)) == 0) return 0;
  if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) {
    return 0;
  }
  if (mbi.RegionSize < 0x60) return 0;
  if (base[0] != 'M' || base[1] != 'Z') return 0;

  const auto* dos = base;
  const std::uint32_t e_lfanew =
      *reinterpret_cast<const std::uint32_t*>(dos + 0x3C);
  // The optional header's SizeOfImage field ends at e_lfanew + 0x54; keep the
  // whole header window inside the queried region before dereferencing.
  if (static_cast<std::size_t>(e_lfanew) + 0x60 > mbi.RegionSize) return 0;
  if (std::memcmp(base + e_lfanew, "PE\0\0", 4) != 0) return 0;

  const std::size_t opt = static_cast<std::size_t>(e_lfanew) + 24;
  const std::uint16_t magic = *reinterpret_cast<const std::uint16_t*>(base + opt);
  if (magic != 0x20B && magic != 0x10B) return 0;

  // SizeOfImage is at OptionalHeader + 0x38 for both PE32 and PE32+.
  const std::uint32_t size_of_image =
      *reinterpret_cast<const std::uint32_t*>(base + opt + 0x38);
  return size_of_image;
}

std::vector<std::uintptr_t> ScanModule(std::uintptr_t module_base, std::size_t module_size,
                                       const BytePattern& p, std::size_t max_matches) {
  std::vector<std::uintptr_t> hits;
  if (module_base == 0 || module_size == 0 || !p.valid()) return hits;

  const std::uintptr_t begin = module_base;
  const std::uintptr_t end = module_base + module_size;

  std::vector<std::uint8_t> buffer;
  std::uintptr_t addr = begin;
  while (addr < end && hits.size() < max_matches) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == 0) break;

    const auto region_base = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
    const std::size_t region_size = mbi.RegionSize;
    if (region_size == 0) break;

    const bool readable = mbi.State == MEM_COMMIT &&
                          (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0 &&
                          (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE |
                                          PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                                          PAGE_EXECUTE_READWRITE |
                                          PAGE_EXECUTE_WRITECOPY)) != 0;

    std::uintptr_t next = region_base + region_size;
    if (readable) {
      std::size_t start = region_base < begin ? (begin - region_base) : 0;
      std::size_t stop = next > end ? static_cast<std::size_t>(end - region_base) : region_size;
      if (stop > start) {
        const std::size_t n = stop - start;
        if (n > (1u << 20)) {
          // Large region: read in overlapping chunks so matches near a chunk
          // boundary are still found. Size the buffer to one chunk, not to the
          // whole region (the target's .text is ~58 MB; sizing to `n` allocated
          // all of it for a walk that only ever uses 1 MiB at a time).
          const std::size_t chunk = (1u << 20);
          buffer.resize(chunk);
          const std::size_t overlap = p.size() > 1 ? p.size() - 1 : 0;
          std::size_t off = 0;
          while (off < n && hits.size() < max_matches) {
            std::size_t take = n - off;
            if (take > chunk) take = chunk;
            std::memcpy(buffer.data(), reinterpret_cast<const void*>(region_base + start + off),
                        take);
            auto sub = ScanRange(buffer.data(), take, region_base + start + off, p,
                                 max_matches - hits.size());
            for (auto h : sub) hits.push_back(h);
            if (take < chunk) break;
            off += (take > overlap) ? take - overlap : take;
          }
        } else {
          buffer.resize(n);
          std::memcpy(buffer.data(), reinterpret_cast<const void*>(region_base + start), n);
          auto sub = ScanRange(buffer.data(), n, region_base + start, p,
                               max_matches - hits.size());
          for (auto h : sub) hits.push_back(h);
        }
      }
    }

    if (next <= addr) break;  // no forward progress
    addr = next;
  }
  return hits;
}

#endif  // _WIN32

}  // namespace dbhsdk
