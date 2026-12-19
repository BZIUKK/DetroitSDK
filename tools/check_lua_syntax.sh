#!/usr/bin/env bash
# Parse-check the embedded Lua sources with the vendored Lua 5.1.5 parser.
#
# `luac -p` only parses, so the stock (double-number) build is enough here. The
# float-patched luac from tools/build_luac_float.ps1 is only needed to emit
# bytecode whose header matches the engine's 4-byte number ABI.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
src="$root/third_party/lua-5.1.5/src"
out="$root/build/luac-syntax"

if [[ ! -d "$src" ]]; then
  echo "vendored Lua 5.1.5 sources not found at $src" >&2
  exit 1
fi

mkdir -p "$out"
cp "$src"/*.c "$src"/*.h "$out"/
rm -f "$out/lua.c"  # the standalone interpreter is not needed

gcc -O2 -std=gnu99 -o "$out/luac" "$out"/*.c -lm
"$out/luac" -p "$root/src/DBHook/lua/boot.lua" "$root/src/DBHook/lua/mod_env.lua"

# Mods are ordinary Lua 5.1 sources; a syntax error in one is a runtime failure
# that only shows up when the loader scans the folder. Active mods only: the
# archive is historical and may hold deliberately broken probes.
mods=("$root"/mods/*.lua "$root"/mods/*/init.lua)
if [[ -e "${mods[0]}" ]]; then
  "$out/luac" -p "${mods[@]}"
fi

# Build the standalone Lua 5.1 interpreter from the same vendored sources and
# run the boot-chunk API harness. The harness stubs the native bindings and
# CppCall, so it exercises the Lua-facing API shape without starting the game.
rm -f "$out/luac.c"
cp "$src/lua.c" "$out"/
gcc -O2 -std=gnu99 -o "$out/lua" "$out"/*.c -lm
"$out/lua" "$root/tests/boot_api.lua" "$root"
echo "Lua syntax OK"
