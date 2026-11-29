# Security policy

DBHook injects code into a single-player game. It is intended for offline use
only and does not interact with multiplayer, anti-cheat or DRM systems.

## Reporting a vulnerability

Please **do not open a public issue** for a security problem. Use GitHub's
private vulnerability reporting on this repository (Security -> Report a
vulnerability). If that is unavailable, contact the maintainer through the
profile linked on the repository.

Useful reports include:

- the affected version (`DBHook.log` banner) and game build SHA-256,
- a description of the impact (for example, a mod escaping the `mods\` sandbox,
  arbitrary file write, or code execution from an untrusted mod),
- reproduction steps or a minimal proof of concept that does not contain game
  files.

## Scope

In scope:

- the `DBH.File` sandbox (`src/DBHook/src/lua/lua_files.cpp`),
- the mod loader, quarantine and hot-reload paths,
- the plugin ABI and plugin host,
- the injector, proxy DLL and launcher,
- anything that lets a mod or a crafted config read or write outside its
  intended area.

Out of scope:

- cheating or online use; the project does not support it,
- vulnerabilities in the game itself or in third-party tools,
- reports that require the attacker to already have local code execution.

## Supported versions

Only the latest release is supported. Fixes are shipped in the next release; see
[`CHANGELOG.md`](CHANGELOG.md).

## Disclosure

Please allow a reasonable window to fix and release before public disclosure.
Credit is given in the release notes unless you prefer otherwise.
