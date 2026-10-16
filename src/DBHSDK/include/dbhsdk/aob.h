#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// Array-of-bytes (AOB) signature scanner.
//
// Signatures are written in the familiar IDA style: hex byte pairs separated by
// spaces, with `??` (or `?`) marking a wildcard byte, e.g.
//
//     "48 8B 0D ?? ?? ?? ?? 48 85 C9 0F 85"
//
// Patterns are intentionally short and anchored: DBHook verifies the
// version-database RVA against a pattern first and only falls back to a full
// module scan (which tolerates minor rebuilds) when the RVA does not validate.
// Nothing here executes target code; scans are read-only memory reads.

namespace dbhsdk {

struct BytePattern {
  std::vector<std::uint8_t> bytes;  // expected byte value (ignored when wild)
  std::vector<std::uint8_t> mask;   // 1 = required, 0 = wildcard
  std::size_t anchor = 0;           // index of the first required byte

  bool valid() const { return !bytes.empty() && bytes.size() == mask.size(); }
  std::size_t size() const { return bytes.size(); }
};

// Parse an IDA-style signature. Returns false on malformed input (empty,
// odd tokens, non-hex text). Wildcard tokens: "??", "?", "**".
bool ParseBytePattern(const char* text, BytePattern& out);

// Scan a contiguous byte range for `p`. Returns up to `max_matches` addresses
// (absolute: range_base + offset). Overlapping matches are reported.
std::vector<std::uintptr_t> ScanRange(const std::uint8_t* data, std::size_t size,
                                      std::uintptr_t range_base, const BytePattern& p,
                                      std::size_t max_matches);

#if defined(_WIN32)
// Size in bytes of the mapped module image at `module_base` (PE SizeOfImage).
// Returns 0 on failure.
std::size_t ModuleImageSize(std::uintptr_t module_base);

// Scan the readable, committed parts of a mapped module image. Regions are
// scanned independently (matches never cross region boundaries).
std::vector<std::uintptr_t> ScanModule(std::uintptr_t module_base, std::size_t module_size,
                                       const BytePattern& p, std::size_t max_matches);
#endif

}  // namespace dbhsdk
