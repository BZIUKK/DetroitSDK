#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// Minimal, dependency-free SHA-256 (FIPS 180-4). Used to key the version
// database on the target executable's hash at runtime.

namespace dbhsdk {

void Sha256(const void* data, std::size_t len, std::uint8_t out[32]);

// Streams the file and returns its lowercase hex digest, or "" on failure.
#if defined(_WIN32)
std::string Sha256FileHex(const wchar_t* path);
#else
std::string Sha256FileHex(const char* path);
#endif

}  // namespace dbhsdk
