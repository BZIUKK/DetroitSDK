#pragma once

// Version of the SDK surface (not the game). Bump when public headers change.
#define DBHSDK_VERSION_MAJOR 0
#define DBHSDK_VERSION_MINOR 6
#define DBHSDK_VERSION_PATCH 0

#define DBHSDK_VERSION_STRING "0.6.0"

namespace dbhsdk {

// The exact Steam build this SDK is version-keyed to. Update when the game
// executable changes (see docs/history/phase0-baseline.md, "Version key").
inline constexpr const char* kTargetExeSha256 =
    "ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF";

inline constexpr const char* kTargetExeName = "DetroitBecomeHuman.exe";

// Returns DBHSDK_VERSION_STRING. Defined in src/dbhsdk.cpp so DBHook links DBHSDK.
const char* version_string();

}  // namespace dbhsdk
