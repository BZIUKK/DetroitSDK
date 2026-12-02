#pragma once

#include <cstddef>

namespace dbh {

// Startup configuration for DBHook.
//
// A setting resolves in this order: the process environment variable (env_name)
// first, then the key in <game>\DBHook.ini, then the built-in default. The
// environment wins, so a one-off run can override the file without editing it.
//
// The file is `key = value`, one per line; blank lines and lines starting with
// ';' or '#' are ignored, keys are case-insensitive, and inline ';' / '#' are
// data, not comments (the script_subst value uses ';' as a rule separator, and
// values may contain '#'). It lives next to the game executable, i.e. the same
// folder as DBHook.dll.
//
// These are all startup-only settings (hook mask, script trace, substitution,
// mod loading): the file is read once, lazily, and cached.

// Fills `out` with the resolved value and returns true when the setting is set
// by either source. `out` is always NUL-terminated.
bool ConfigGet(const char* key, const char* env_name, char* out, std::size_t out_size);

// Boolean form. Unset -> `def`; set to anything whose first character is
// 0/f/F/n/N -> false; otherwise true. Matches DBH_TRACE_SCRIPTS's documented
// behaviour (unset means "on").
bool ConfigGetBool(const char* key, const char* env_name, bool def);

// Integer form, clamped to [min_value, max_value]. Unset or non-numeric ->
// `def`. Used for the timing knobs (`log_flush_ms`, `mod_poll_ms`).
int ConfigGetInt(const char* key, const char* env_name, int def, int min_value, int max_value);

// Logs one INFO line describing the ini that was loaded (count + path), or that
// no DBHook.ini was found. Called by bootstrap after the log level is applied,
// so a quiet log_level also quiets this line.
void ConfigLogSummary();

}  // namespace dbh
