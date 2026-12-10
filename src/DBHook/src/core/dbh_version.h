#pragma once

// Single source of truth for the DBHook build version.
//
// Bump this on every shipped DBHook.dll change. The startup banner and the Lua
// `DBH.version` value both read it, so the log and the script-visible version
// can never drift apart (they did: the banner used to print only the *SDK*
// version while DBH.version was a hard-coded literal in lua_bridge.cpp).
//
// Note this is distinct from DBHSDK_VERSION_STRING in dbhsdk/version.h, which
// versions the public SDK surface.
#define DBHOOK_VERSION_STRING "0.14.11"
