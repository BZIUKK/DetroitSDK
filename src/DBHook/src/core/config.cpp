#include "config.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>

#include "log.h"

namespace dbh {
namespace {

std::map<std::string, std::string> g_cfg;
std::once_flag g_cfg_once;
int g_cfg_count = 0;
std::wstring g_cfg_path;
bool g_cfg_found = false;

constexpr std::size_t kMaxIniBytes = 64 * 1024;

bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

std::string Trim(const std::string& s) {
  std::size_t a = 0;
  std::size_t b = s.size();
  while (a < b && IsSpace(s[a])) ++a;
  while (b > a && IsSpace(s[b - 1])) --b;
  return s.substr(a, b - a);
}

std::string Lower(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return s;
}

std::string Narrow(const std::wstring& w) {
  std::string out;
  out.reserve(w.size());
  for (wchar_t c : w) out.push_back(c < 0x80 ? static_cast<char>(c) : '?');
  return out;
}

// <folder of the running executable>\DBHook.ini. DBHook.dll is injected into the
// game, so the main module is the game executable: this is the game root.
bool IniPath(std::wstring& out) {
  wchar_t path[MAX_PATH * 2];
  const DWORD n = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
  if (n == 0 || n >= std::size(path)) return false;
  std::wstring p(path, n);
  const std::size_t slash = p.find_last_of(L'\\');
  if (slash == std::wstring::npos) return false;
  out.assign(p, 0, slash);
  out += L"\\DBHook.ini";
  return true;
}

void LoadConfig() {
  std::wstring file;
  if (!IniPath(file)) return;
  g_cfg_path = file;
  HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return;  // no file: environment + defaults only
  g_cfg_found = true;

  std::string data;
  char buf[4096];
  DWORD got = 0;
  bool truncated = false;
  while (ReadFile(h, buf, sizeof(buf), &got, nullptr) && got > 0) {
    // Read one byte past the cap so an exactly-full file is not mistaken for a
    // truncated one. Anything beyond the cap is discarded at a line boundary.
    const std::size_t room = kMaxIniBytes + 1 - data.size();
    const std::size_t take = got < room ? got : room;
    data.append(buf, take);
    if (take < got || data.size() > kMaxIniBytes) {
      truncated = true;
      break;
    }
  }
  CloseHandle(h);

  if (truncated) {
    // Never parse a partial final line: a 64 KiB cut in the middle of a value
    // would silently install a truncated setting.
    const std::size_t keep = data.rfind('\n', kMaxIniBytes - 1);
    data.resize(keep == std::string::npos ? 0 : keep + 1);
    LogWarn("cfg: DBHook.ini exceeds %zu bytes; ignoring the trailing partial line",
            kMaxIniBytes);
  }

  int count = 0;
  std::size_t pos = 0;
  while (pos < data.size()) {
    std::size_t nl = data.find('\n', pos);
    if (nl == std::string::npos) nl = data.size();
    std::string line = Trim(data.substr(pos, nl - pos));
    pos = nl + 1;
    if (line.empty() || line[0] == ';' || line[0] == '#') continue;
    // Only whole-line comments are special. Both ';' and '#' are data inside a
    // value: script_subst/seq_subst use ';' as a rule separator, and paths or
    // replacement strings may legitimately contain '#'.
    const std::size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string key = Lower(Trim(line.substr(0, eq)));
    const std::string val = Trim(line.substr(eq + 1));  // inline ';' is data, not a comment
    if (key.empty()) continue;
    g_cfg[key] = val;
    ++count;
  }
  g_cfg_count = count;
}

}  // namespace

bool ConfigGet(const char* key, const char* env_name, char* out, std::size_t out_size) {
  if (out == nullptr || out_size == 0) return false;
  out[0] = '\0';
  std::call_once(g_cfg_once, LoadConfig);

  if (env_name != nullptr && env_name[0] != '\0') {
    const DWORD n = GetEnvironmentVariableA(env_name, out, static_cast<DWORD>(out_size));
    if (n > 0 && n < out_size) return true;
    if (n >= out_size) return false;  // present but too long: treat as unset
  }

  const auto it = g_cfg.find(Lower(std::string(key != nullptr ? key : "")));
  if (it == g_cfg.end() || it->second.empty()) return false;  // empty value == unset
  std::snprintf(out, out_size, "%s", it->second.c_str());
  return true;
}

bool ConfigGetBool(const char* key, const char* env_name, bool def) {
  char v[16];
  if (!ConfigGet(key, env_name, v, sizeof(v))) return def;
  const char c = v[0];
  return !(c == '0' || c == 'f' || c == 'F' || c == 'n' || c == 'N');
}

int ConfigGetInt(const char* key, const char* env_name, int def, int min_value, int max_value) {
  char v[32];
  if (!ConfigGet(key, env_name, v, sizeof(v))) return def;
  char* end = nullptr;
  // Accept 0x... for masks while keeping ordinary values decimal (base 0 would
  // reinterpret a leading zero, e.g. mod_poll_ms=0100, as octal).
  const int base = (v[0] == '0' && (v[1] == 'x' || v[1] == 'X')) ? 16 : 10;
  const long parsed = std::strtol(v, &end, base);
  if (end == v) return def;
  while (IsSpace(*end)) ++end;
  if (*end != '\0') return def;  // reject trailing junk such as "123abc"
  if (parsed < min_value) return min_value;
  if (parsed > max_value) return max_value;
  return static_cast<int>(parsed);
}

void ConfigLogSummary() {
  std::call_once(g_cfg_once, LoadConfig);
  if (g_cfg_found) {
    LogInfo("cfg: loaded %d setting(s) from %s", g_cfg_count, Narrow(g_cfg_path).c_str());
  } else {
    LogInfo("cfg: no DBHook.ini next to the game executable; defaults in effect");
  }
}

}  // namespace dbh
