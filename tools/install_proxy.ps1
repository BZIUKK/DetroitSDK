# install_proxy.ps1 - install / uninstall the DXGI_Helper.dll proxy (Phase 2).
#
# Installs DBHook via the game's own dynamically-loaded DXGI_Helper.dll:
#   game\DXGI_Helper.dll       <- our proxy (build\bin\DXGI_Helper.dll)
#   game\DXGI_Helper_orig.dll  <- the original helper (renamed, kept for forwarding)
#   game\DBHook.dll            <- the hook (loaded by the proxy)
#
# Usage:
#   powershell -ExecutionPolicy Bypass -File tools\install_proxy.ps1 install
#   powershell -ExecutionPolicy Bypass -File tools\install_proxy.ps1 uninstall
#   powershell -ExecutionPolicy Bypass -File tools\install_proxy.ps1 status
#
# The game must be closed before install/uninstall (files are locked while running).

param(
  [Parameter(Mandatory = $true, Position = 0)]
  [ValidateSet('install', 'uninstall', 'status')]
  [string]$Action,
  [string]$GameDir = '',
  [string]$BuildDir = ''
)

$ErrorActionPreference = 'Stop'
$scriptDir = $PSScriptRoot
if (-not $scriptDir) { $scriptDir = Split-Path -Parent $PSCommandPath }
if (-not $scriptDir) { $scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path }
if (-not $GameDir) {
  # Prefer the real Steam install (that is what a Steam launch loads).
  $steam = (Get-ItemProperty -Path 'HKCU:\Software\Valve\Steam' -Name SteamPath `
              -ErrorAction SilentlyContinue).SteamPath
  if ($steam) {
    $cand = Join-Path $steam 'steamapps\common\Detroit Become Human'
    if (Test-Path (Join-Path $cand 'DetroitBecomeHuman.exe')) { $GameDir = $cand }
  }
  if (-not $GameDir) { $GameDir = Join-Path $scriptDir '..\game' }
}
if (-not $BuildDir) { $BuildDir = Join-Path $scriptDir '..\build\bin' }
$GameDir = (Resolve-Path $GameDir).Path

function Assert-GameClosed {
  $p = Get-Process -Name 'DetroitBecomeHuman' -ErrorAction SilentlyContinue
  if ($p) { throw "DetroitBecomeHuman.exe is running (pid $($p.Id)). Close it first." }
}

$helper = Join-Path $GameDir 'DXGI_Helper.dll'
$orig = Join-Path $GameDir 'DXGI_Helper_orig.dll'
$dbhook = Join-Path $GameDir 'DBHook.dll'

switch ($Action) {
  'status' {
    Write-Host "Game dir             : $GameDir"
    Write-Host ("DXGI_Helper.dll      : " + (Test-Path $helper))
    Write-Host ("DXGI_Helper_orig.dll : " + (Test-Path $orig))
    Write-Host ("DBHook.dll           : " + (Test-Path $dbhook))
    if (Test-Path $orig) {
      Write-Host "=> proxy appears INSTALLED (original kept as DXGI_Helper_orig.dll)"
    } else {
      Write-Host "=> proxy NOT installed (or original was never renamed)"
    }
  }
  'install' {
    Assert-GameClosed
    $srcProxy = Join-Path $BuildDir 'DXGI_Helper.dll'
    $srcHook = Join-Path $BuildDir 'DBHook.dll'
    if (-not (Test-Path $srcProxy)) { throw "missing $srcProxy - build first" }
    if (-not (Test-Path $srcHook)) { throw "missing $srcHook - build first" }

    if (Test-Path $orig) {
      Write-Host "original already renamed to DXGI_Helper_orig.dll (updating proxy)"
    } else {
      if (-not (Test-Path $helper)) { throw "no $helper to back up" }
      Move-Item -LiteralPath $helper -Destination $orig
      Write-Host "backed up original -> DXGI_Helper_orig.dll"
    }
    Copy-Item -LiteralPath $srcProxy -Destination $helper -Force
    Copy-Item -LiteralPath $srcHook -Destination $dbhook -Force
    Write-Host "installed proxy + DBHook.dll. Launch the game from Steam."
  }
  'uninstall' {
    Assert-GameClosed
    if (Test-Path $orig) {
      Move-Item -LiteralPath $orig -Destination $helper -Force
      Write-Host "restored original DXGI_Helper.dll"
    } else {
      Write-Host "no DXGI_Helper_orig.dll found; nothing to restore"
    }
    if (Test-Path $dbhook) { Remove-Item -LiteralPath $dbhook -Force; Write-Host "removed DBHook.dll" }
  }
}
