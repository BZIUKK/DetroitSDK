// DBH.File: the mods-folder-only file API, plus the path validation that keeps
// a mod from escaping `<game>\mods`.
#include "lua_internal.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace dbh {

// --- DBH.File (mods directory only) -----------------------------------------

// Mods run in a bare environment with no io library, so a player-editable
// config needs a native door. Only paths inside `<game>\mods` are reachable:
// a mod may use subdirectories (`MyMod/thing.cfg`), but every component is
// validated (no `..`, no absolute path, no drive letter, no separators inside a
// component beyond the path separators themselves), so a mod cannot read or
// write anywhere else in the install.
// Resolved once: the DLL path cannot change while the module is loaded, and a
// mod may call DBH.File from inside OnFrame. Returning a reference avoids a
// GetModuleFileNameW + string allocation per call.
const std::wstring& ModsDirPath() {
  // Resolve from the DLL, not the game executable: the mod loader (ResolveModDir)
  // uses g_self too, and DBH.File must see the same folder the loader scans even
  // when the DLL is injected from elsewhere.
  static const std::wstring path = [] {
    wchar_t dll[MAX_PATH * 2] = {0};
    const DWORD n = GetModuleFileNameW(g_self, dll, static_cast<DWORD>(std::size(dll)));
    if (n == 0 || n >= std::size(dll)) return std::wstring();
    std::wstring p(dll, n);
    const std::size_t slash = p.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return std::wstring();
    p.resize(slash + 1);
    p += L"mods\\";
    return p;
  }();
  return path;
}

// Windows reserves the DOS device names in every directory; a mod writing to
// "CON" would hit the console device, not a file under mods\.
bool IsReservedComponent(const char* s, std::size_t n) {
  static const char* const kReserved[] = {
      "CON",  "PRN",  "AUX",  "NUL",  "COM1", "COM2", "COM3", "COM4", "COM5",
      "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5",
      "LPT6", "LPT7", "LPT8", "LPT9"};
  std::size_t stem = 0;
  while (stem < n && s[stem] != '.') ++stem;
  for (const char* r : kReserved) {
    const std::size_t rl = std::strlen(r);
    if (stem != rl) continue;
    bool same = true;
    for (std::size_t i = 0; i < rl; ++i) {
      char c = s[i];
      if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
      if (c != r[i]) {
        same = false;
        break;
      }
    }
    if (same) return true;
  }
  return false;
}

// Converts a mods-relative path to UTF-16 with '\' separators.
bool ModFileName(const char* name, std::wstring& out) {
  if (name == nullptr) return false;
  const std::size_t len = std::strlen(name);
  if (len == 0 || len > 160) return false;
  if (name[0] == '/' || name[0] == '\\') return false;             // absolute
  if (len >= 2 && name[1] == ':') return false;                    // drive letter
  std::string norm;
  norm.reserve(len);
  std::size_t comp_start = 0;
  for (std::size_t i = 0; i <= len; ++i) {
    const char c = (i < len) ? name[i] : '\0';
    if (i == len || c == '/' || c == '\\') {
      const std::size_t comp_len = i - comp_start;
      if (comp_len == 0 || comp_len > 64) return false;
      // Windows silently strips trailing dots/spaces, which would let two
      // different mod paths resolve to the same file.
      if (name[i - 1] == '.' || name[i - 1] == ' ') return false;
      if (comp_len == 1 && name[comp_start] == '.') return false;
      if (comp_len == 2 && name[comp_start] == '.' && name[comp_start + 1] == '.') return false;
      if (IsReservedComponent(name + comp_start, comp_len)) return false;
      if (!norm.empty()) norm.push_back('\\');
      for (std::size_t k = comp_start; k < i; ++k) {
        const char ch = name[k];
        if (ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' ||
            ch == '|') {
          return false;
        }
        if (static_cast<unsigned char>(ch) < 0x20) return false;
        norm.push_back(ch);
      }
      comp_start = i + 1;
    }
  }
  if (norm.empty()) return false;
  const int wlen = MultiByteToWideChar(CP_UTF8, 0, norm.data(), static_cast<int>(norm.size()),
                                       nullptr, 0);
  if (wlen <= 0) return false;
  out.assign(static_cast<std::size_t>(wlen), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, norm.data(), static_cast<int>(norm.size()), &out[0], wlen);
  return true;
}

// DBH.File.Read(name) -> string|nil. Capped so a runaway file cannot allocate
// an unbounded block on the Lua thread.
int LuaFileRead(void* L) {
  const char* name = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  std::wstring leaf;
  if (!ModFileName(name, leaf)) {
    LuaPushNil(L);
    return 1;
  }
  const std::wstring& dir = ModsDirPath();
  if (dir.empty()) {
    LuaPushNil(L);
    return 1;
  }
  const std::wstring path = dir + leaf;
  FILE* f = _wfopen(path.c_str(), L"rb");
  if (f == nullptr) {
    LuaPushNil(L);
    return 1;
  }
  std::string text;
  char buf[4096];
  while (text.size() < 65536) {
    const std::size_t want = (std::min)(sizeof(buf), std::size_t{65536} - text.size());
    const std::size_t got = std::fread(buf, 1, want, f);
    if (got == 0) break;
    text.append(buf, got);
  }
  std::fclose(f);
  return LuaPushString(L, text) ? 1 : 0;
}

// DBH.File.Write(name, text) -> true|false.
int LuaFileWrite(void* L) {
  // Cap a single write at the same 16 MB the mod loader accepts, so a buggy mod
  // cannot fill the disk (or stall the Lua thread) with one call.
  constexpr std::size_t kMaxFileWrite = 16u * 1024 * 1024;
  const char* name = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  std::size_t len = 0;
  const char* text = (g_tolstring != nullptr) ? g_tolstring(L, 2, &len) : nullptr;
  std::wstring leaf;
  if (text == nullptr || len > kMaxFileWrite || !ModFileName(name, leaf)) {
    return LuaPushBool(L, false) ? 1 : 0;
  }
  const std::wstring& dir = ModsDirPath();
  if (dir.empty()) return LuaPushBool(L, false) ? 1 : 0;
  const std::wstring path = dir + leaf;
  FILE* f = _wfopen(path.c_str(), L"wb");
  if (f == nullptr) return LuaPushBool(L, false) ? 1 : 0;
  const std::size_t wrote = std::fwrite(text, 1, len, f);
  std::fclose(f);
  return LuaPushBool(L, wrote == len) ? 1 : 0;
}

// DBH.File.Exists(name) -> true|false. Lets a mod decide whether to write a
// template before reading, or replace a config version without a failed read.
int LuaFileExists(void* L) {
  const char* name = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  std::wstring leaf;
  if (!ModFileName(name, leaf)) return LuaPushBool(L, false) ? 1 : 0;
  const std::wstring& dir = ModsDirPath();
  if (dir.empty()) return LuaPushBool(L, false) ? 1 : 0;
  const std::wstring path = dir + leaf;
  return LuaPushBool(L, GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) ? 1 : 0;
}

// DBH.File.Delete(name) -> true|false. Same mods-folder-only rule as Read/Write.
int LuaFileDelete(void* L) {
  const char* name = (g_tolstring != nullptr) ? g_tolstring(L, 1, nullptr) : nullptr;
  std::wstring leaf;
  if (!ModFileName(name, leaf)) return LuaPushBool(L, false) ? 1 : 0;
  const std::wstring& dir = ModsDirPath();
  if (dir.empty()) return LuaPushBool(L, false) ? 1 : 0;
  const std::wstring path = dir + leaf;
  return LuaPushBool(L, DeleteFileW(path.c_str()) != 0) ? 1 : 0;
}

}  // namespace dbh
