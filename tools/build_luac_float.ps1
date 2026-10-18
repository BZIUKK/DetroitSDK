<#
.SYNOPSIS
Build a `luac` that emits chunks with the engine's 4-byte number/size ABI.

.DESCRIPTION
The game embeds Lua 5.1 built with `lua_Number` = `float` and 32-bit sizes in
the bytecode header. Stock `luac` writes 8-byte doubles and `sizeof(size_t)`
(8 on Win64), which the engine's `lua_load` rejects.

The vendored tree under `third_party/lua-5.1.5/` stays pristine; this script
copies `src/` into `build/luac-float/` and patches the copy:

    luaconf.h   LUA_NUMBER_DOUBLE removed, LUA_NUMBER float,
                LUA_NUMBER_SCAN "%f", LUA_NUMBER_FMT "%.9g"
    ldump.c     the two serialized string-length locals become `unsigned int`
    lundump.c   LoadString's size local becomes `unsigned int`, and the header
                writes `sizeof(unsigned int)` instead of `sizeof(size_t)`

Then it compiles every `.c` except `lua.c` (the interpreter) and links `luac`.

.EXAMPLE
powershell -ExecutionPolicy Bypass -File tools\build_luac_float.ps1
#>
[CmdletBinding()]
param(
    [string]$OutDir = ''
)

$ErrorActionPreference = 'Stop'

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = (Resolve-Path (Join-Path $scriptDir '..')).Path
if (-not $OutDir) {
    $OutDir = Join-Path $root 'build\luac-float'
}

$src = Join-Path $root 'third_party\lua-5.1.5\src'
if (-not (Test-Path $src)) {
    throw "vendored Lua 5.1.5 sources not found at $src"
}

function Set-Patch {
    param(
        [string]$Path,
        [string]$Pattern,
        [string]$Replacement,
        [string]$Label
    )
    $text = Get-Content $Path -Raw
    $count = [regex]::Matches($text, $Pattern).Count
    if ($count -ne 1) {
        throw "$Label : expected exactly 1 match in $Path, found $count"
    }
    $patched = [regex]::Replace($text, $Pattern, $Replacement)
    Set-Content -Path $Path -Value $patched -NoNewline
}

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
Get-ChildItem -Path $src -Filter *.h | Copy-Item -Destination $OutDir -Force
Get-ChildItem -Path $src -Filter *.c |
    Where-Object { $_.Name -ne 'lua.c' } |
    Copy-Item -Destination $OutDir -Force

$conf = Join-Path $OutDir 'luaconf.h'
Set-Patch $conf '(?m)^#define LUA_NUMBER_DOUBLE\s*\r?\n' '' 'luaconf: LUA_NUMBER_DOUBLE'
Set-Patch $conf '(?m)^#define LUA_NUMBER\s+double' "#define LUA_NUMBER`tfloat" 'luaconf: LUA_NUMBER'
Set-Patch $conf '(?m)^#define LUA_NUMBER_SCAN\s+"%lf"' "#define LUA_NUMBER_SCAN`t`t`"%f`"" 'luaconf: LUA_NUMBER_SCAN'
Set-Patch $conf '(?m)^#define LUA_NUMBER_FMT\s+"%.14g"' "#define LUA_NUMBER_FMT`t`t`"%.9g`"" 'luaconf: LUA_NUMBER_FMT'

$dump = Join-Path $OutDir 'ldump.c'
Set-Patch $dump 'size_t size=0;' 'unsigned int size=0;' 'ldump: empty string size'
Set-Patch $dump 'size_t size=s->tsv\.len\+1;' 'unsigned int size=(unsigned int)(s->tsv.len+1);' 'ldump: string size'

$undump = Join-Path $OutDir 'lundump.c'
Set-Patch $undump '(?m)^ size_t size;\s*\r?\n LoadVar\(S,size\);' " unsigned int size;`r`n LoadVar(S,size);" 'lundump: LoadString size'
Set-Patch $undump '\*h\+\+=\(char\)sizeof\(size_t\);' '*h++=(char)sizeof(unsigned int);' 'lundump: header size_t'

$cfiles = Get-ChildItem -Path $OutDir -Filter *.c | ForEach-Object { $_.FullName }
$exe = Join-Path $OutDir 'luac.exe'
& gcc -O2 -std=gnu99 -o $exe @cfiles -lm
if ($LASTEXITCODE -ne 0) {
    throw "gcc failed with exit code $LASTEXITCODE"
}

& $exe -v
Write-Host "built $exe"
