# Audio hooks and the native chapter score

This note documents the audio side of DBHook: the shipped script-path music
filter, the native Wwise path that bypasses it, the event-hash scheme used by
the engine, the chapter-1 score event, the Frida proof, and the version-keyed
native filter shipped in 0.8.0. It also records the mod-scan performance problem
found while testing the native path.

- **Status:** both filters ship in DBHook 0.8.0. The native filter is an entry
  thunk on `FUN_1406aeca0` plus a separate native-hash list
  (`src/DBHook/src/audio/audio.{h,cpp}`, generated `audio_events.h`). Its custom list
  is **empty by default**, so no chapter-1 hash ships as a global mute; a mod
  opts in through `DBH.Audio`. Treat every native address here as target-keyed,
  not a stable API.
- **Target SHA-256:**
  `ECF52321921387E683904E089082D76B973326FC093AF14E524056715519C1CF`
  (`game/DetroitBecomeHuman.exe`, Steam app 1222140, ICE `8.0.4.Fix` retail).
- **Address convention:** image base `0x140000000`; runtime address is
  `module_base + RVA`. The build is ASLR-relocated.
- **Verified live:** 2026-10-20, chapter 0101 (The Hostage), on the retail
  Steam build above.

---

## 1. Two audio paths

The game does not have one sound path. Music can reach Wwise through two
different routes, and the existing DBHook filter only sees one of them.

| Path | Entry point | What DBHook sees | Filtered today? |
|---|---|---|---|
| Lua script path | `CppCall(soundEmitter, "PostComSoundEvent", eventUserdata, routing)` | `DetourCppCall` -> `FilterPostComSoundEvent` | **Yes** |
| Native path | engine code -> engine vtable `+0xA8` (`FUN_1406aeca0`) -> inner engine object vtable `+0x50` | `dbh_audio_thunk` -> `dbh_audio_on_post` (no event-bus event) | **Yes, when the 0.8.0 hook is installed and the native filter is enabled** |

The distinction explains the two very different results seen during the
investigation:

- The **menu music** is posted by Lua through `PostComSoundEvent`; blocking its
  `ComSoundEvent` ID (`13076`, `Play_DT_MENU_PGW_BACKGROUND_LP`) works.
- The **chapter score** is posted natively. Lua-level event filtering, state
  filtering, and `COM_SOUND_MANAGER` method hooks do not stop it. It has to be
  caught at the native engine call.

---

## 2. Script path: `CppCall` -> `PostComSoundEvent`

The shipped filter is `FilterPostComSoundEvent` in
`src/DBHook/src/core/hooks.cpp:1329`. It is called from `DetourCppCall` at
`src/DBHook/src/core/hooks.cpp:1404`, before the trampoline runs the engine call.

It only acts when all of these are true:

- at least 120 frames have elapsed (`g_frame_count >= 120`);
- the Lua call has at least three arguments;
- the method string is exactly `PostComSoundEvent`;
- argument 3 is Lua userdata;
- the userdata's event pointer (`userdata + 0x30`) is readable;
- the event type at `event + 0x04` is `0x03FF` (`COM_SOUND_EVENT`).

The event layout used by the filter is:

| Offset | Meaning |
|---|---|
| `event + 0x00` | event hash (`u32`) |
| `event + 0x04` | type tag; `0x03FF` = `COM_SOUND_EVENT` |
| `event + 0x08` | `ComSoundEvent` ID (`u32`) |

`IsMusicEventId` binary-searches the sorted `kMusicEventIds[]` array in
`src/DBHook/src/audio/music_events.h:12`. The array currently holds 595 IDs generated
from the `COM_SOUND_EVENT` metadata in BigFile. It deliberately excludes
stop/mute/silence/none/fade-out/pause events; those must still reach the engine
so a track that is already playing can be ended.

The name policy lives next to the filter:

- `IsMusicEventName` (`src/DBHook/src/core/hooks.cpp:1274`) matches `music`, `song`,
  `soundtrack`, or `menu_pgw_background`, case-insensitively.
- `IsMusicStopName` (`src/DBHook/src/core/hooks.cpp:1283`) matches `stop`, `mute`,
  `silence`, `none`, `fadeout`, `fade_out`, or `pause`.
- `ShouldDropSoundEvent` (`src/DBHook/src/core/hooks.cpp:1290`) drops only a music
  name that is not also a stop name.

This is the path that fixed the menu loop. It is also the reason the filter is
sometimes called the "native music filter" in code comments; despite the name,
it is a **script-path** filter and does not intercept native Wwise posts.

---

## 3. Native path: engine vtable `+0xA8`

### 3.1 The shared script helper is not the score path

All `COM_SOUND_MANAGER` `PostEvent_*` script methods funnel through
`FUN_1409f0df0` (`RVA 0x9F0DF0`). Its callers are the script callbacks
`PostEvent_OnSoundComponent`, `PostEvent_OnScriptEntity`, `PostEvent_OnAddress`,
and the position/name variants. Its core is:

```c
plVar1 = DAT_142a17508;                 // engine object
uVar2 = *(ulong *)(param_1 + 0x30);     // event id/hash
if (uVar2 == 0) {
  // optionally strtoul a decimal string at param_1 + 0x38
}
(**(code **)(*plVar1 + 0xA8))(plVar1, uVar2, param_1 + 0x88,
                              param_2, 0, param_3);
```

So `FUN_1409f0df0` is the **script** post helper. It calls the same engine
slot the native score uses, but the chapter score does not pass through this
Lua wrapper. Hooking `COM_SOUND_MANAGER` methods or `FUN_1409f0df0` only covers
script-originated posts.

### 3.2 The engine wrapper

The engine object is the global pointer `DAT_142a17508`
(`RVA 0x2A17508`, VA `0x142A17508`). It is **zero in the file image** and is
initialized at runtime; a static read gives zeros. Its vtable slot `+0xA8`
points at `FUN_1406aeca0` (`RVA 0x6AECA0`).

The decompiled wrapper is:

```c
longlong FUN_1406aeca0(longlong *param_1, undefined8 param_2,
                       undefined8 param_3, undefined8 param_4,
                       undefined8 param_5, undefined4 param_6)
{
  lVar1 = (**(code **)(*(longlong *)param_1[0x1a] + 0x50))
            ((longlong *)param_1[0x1a], param_2, param_3, 0,
             param_4, param_5, param_6);
  if (lVar1 != 0) {
    FUN_1401ae080(param_1 + 9, lVar1, param_4);
    if (/* byte at param_1 + 0x102 */ &&
        /* event id is not in the hardcoded exception list */) {
      (**(code **)(*param_1 + 200))(param_1, lVar1, 0, 4);
    }
  }
  return lVar1;
}
```

Key points:

- `param_1[0x1a]` is the inner engine sub-object at `engine + 0xD0`.
- The actual post is that sub-object's vtable slot `+0x50`.
- `param_2` is the 32-bit event ID/hash seen by the native logger.
- The wrapper skips its follow-up `*param_1 + 200` call for a hardcoded set of
  event IDs. Those IDs are **not** a music filter; their purpose was not
  recovered. Do not infer music from them.

The hardcoded exception IDs in the wrapper are:

```text
0x70BBE9CB  0x4EF902FA  0x49E41779  0xD20C2C58
0x514D28C6  0x5385257E  0xD82A4F1D  0x7FA1CE35
0x637D855A  0xCA81DA84  0x9217219B  0xE4842835
0xE10B067C  0xA554EA06  0xF623E9E7  0xBC93A2D0
```

### 3.3 The inner post slot

In the live session, the runtime values were:

- module base `0x7FF675B60000`;
- engine object `0x80380020` (heap, not in the image);
- engine vtable `0x7FF677961050` (`VA 0x141E01050`);
- engine `+0xD0` -> inner object `0x80200C60`;
- inner object vtable `0x7FF677960F20` (`VA 0x141E00F20`);
- inner vtable `+0x50` -> `0x7FF676210D50` (`VA 0x1406B0D50`).

The inner post handler was not decompiled; it was observed and saved as the
original function for the Frida test. The engine wrapper's return value is a
playing ID (`lVar1`), and it checks `lVar1 != 0` before doing follow-up work.
That is why returning 0 from the inner post is a safe way to drop an event:
the wrapper sees a failed post and stops.

### 3.4 `CustomizeBusMixing` is a separate path (and currently a dead end)

The script method `CustomizeBusMixing` is registered by `FUN_1409f26c0`
(`RVA 0x9F26C0`). It builds a string and calls engine vtable `+0x190`
(`FUN_1406af9a0`, `RVA 0x6AF9A0`) with three floats.

The bus-mix implementation does:

1. build a local string object from the bus-name argument;
2. resolve the name through engine vtable `+0x98` to a bus ID;
3. call the inner engine sub-object's vtable `+0xD0` with the bus ID and the
   float parameters.

So the method does resolve a **bus name**, not an event name. The test
`CustomizeBusMixing("Music", 0, 0, 0)` returned `ok=true` but had no audible
effect. Either `"Music"` is not the engine's bus name, or the score is not on a
bus this method reaches. No dedicated Music aux bus or music RTPC was found in
the BigFile metadata (the 128 aux buses are room/reverb zones; the 119 RTPCs
contain no music-volume control). `SetUserMusicVolume(0)` was also inert: it
returned success and its getters read 0, but the score did not change.

Treat bus mixing as unresolved until a real bus name or bus ID is recovered.

---

## 4. Binary map

| Item | RVA | VA | Notes |
|---|---:|---:|---|
| engine singleton pointer `DAT_142a17508` | `0x2A17508` | `0x142A17508` | zero in the file; runtime-initialized |
| engine vtable | `0x1E01050` | `0x141E01050` | observed at runtime |
| engine vtable `+0xA8` | - | `0x141E010F8` | native PostEvent |
| native PostEvent `FUN_1406aeca0` | `0x6AECA0` | `0x1406AECA0` | wrapper; forwards to inner `+0x50` |
| engine vtable `+0x190` | - | `0x141E011E0` | `CustomizeBusMixing` |
| `CustomizeBusMixing` `FUN_1406af9a0` | `0x6AF9A0` | `0x1406AF9A0` | bus-name lookup + apply |
| script `CustomizeBusMixing` callback | `0x9F26C0` | `0x1409F26C0` | calls engine vtable `+0x190` |
| script post helper `FUN_1409f0df0` | `0x9F0DF0` | `0x1409F0DF0` | shared by `PostEvent_*` COM methods |
| inner engine object | - | `engine + 0xD0` | `param_1[0x1a]` |
| inner object vtable | `0x1E00F20` | `0x141E00F20` | observed at runtime |
| inner object vtable `+0x50` | - | `0x141E00F70` | actual post |
| inner post handler | `0x6B0D50` | `0x1406B0D50` | observed; not decompiled |

Runtime addresses are `module_base + RVA`. Do **not** hardcode the heap engine
pointer or the runtime vtable address; resolve them from the module base and the
singleton slot at runtime.

---

## 5. Event IDs and hashing

The game uses two related identifiers:

- **`ComSoundEvent` ID** - the small ID in the shipped metadata, e.g. `12165`
  for `Music_Play_Hostage`. This is what `kMusicEventIds[]` stores and what
  `FilterPostComSoundEvent` compares.
- **Native event hash** - the 32-bit value passed to the engine, e.g.
  `0x7F759221` for the same event.

The native hash is **FNV-1 32-bit over the lowercase event name** (not FNV-1a):

```text
h = 0x811C9DC5
for each lowercase ASCII character c:
    h = (h * 0x01000193) mod 2^32
    h = h XOR ord(c)
```

Verification: `M01_Mix_Okami_Guitarist_End` hashes to `0x09DBC831`
(165,398,577), which is exactly the `GetEventID()` value read live from the
game's event object.

Useful chapter-1 mappings:

| Name | ComSoundEvent ID | Native hash |
|---|---:|---:|
| `Music_Play_Hostage` | 12165 | `0x7F759221` |
| `Music_Set_State_Apartment_Low_1` | 243 | `0x5D550EF1` |
| `Music_Set_State_Apartment_Low_2` | 244 | `0x5D550EF2` |
| `Music_Set_State_None` | 247 | `0xDD2F9A3A` |
| `Play_Trigger_Music_Room_Transition_1` | 1457 | `0x378A752A` |
| `Evt_Sd_0101_Mix_Music_Dv_A` | 1160 | `0x9B642F67` |
| `Evt_Sd_0101_Mix_Music_Dv_R_m6db` | 1162 | `0x6861AA0C` |
| `Evt_Sd_0101_Mix_Music_Rv` | 1163 | `0x737399D9` |

The full working tables used during the investigation are local, gitignored
artifacts:

- all event names: `all_events.tsv`
- all names + hashes: `event_hashes.tsv`
- names containing `music`: `music_hashes.tsv`

They are derived from BigFile `COM_SOUND_EVENT` metadata plus the FNV-1 rule
above.

---

## 6. Chapter 1 proof: `Music_Play_Hostage`

The native logger was attached to `FUN_1406aeca0` and the last checkpoint was
reloaded. The score start appeared at the reload boundary:

- `Music_Play_Hostage`, `ComSoundEvent` 12165, hash `0x7F759221`
- posted immediately before `Music_Set_State_None` (`0xDD2F9A3A`)

Blocking only `0x7F759221` at the inner vtable slot `+0x50` (return 0, call the
saved original for every other event) produced the result the user confirmed:
**the chapter score did not start; footsteps, dialogue, ambience, UI, and other
gameplay audio remained.**

Important testing details:

- The block must be installed **before** the score starts. Blocking after the
  event has already been posted does not stop the currently playing instance.
  Reload a checkpoint (in-game) with the block active to test the start.
- The native logger still sees the blocked ID because it hooks the outer
  wrapper; the block happens one level below, at the inner `+0x50` call.
- Returning 0 relies on the wrapper's `lVar1 != 0` check. That behavior was
  observed in chapter 1; verify it per chapter if integrating.

---

## 7. Scope: this is chapter 1 only

`0x7F759221` / `Music_Play_Hostage` is **chapter 0101-specific**. Do not assume
it mutes other chapters.

The event table contains only two names matching `Music_Play_*`:

| Name | ComSoundEvent ID | Native hash |
|---|---:|---:|
| `Music_Play_Hostage` | 12165 | `0x7F759221` |
| `A02_Music_Play_Trigger_Kara_Outro_Stress` | 21144 | `0xD34FAE77` |

Other chapters use different names and structures. Chapter 0101 also has
`Music_Set_State_*`, `Evt_Sd_0101_Mix_Music_*`, and `_0101_MixBus_Music_*`
events; those are state/mix controls, not necessarily the score start. Do not
blindly block every `Music_Set_State_*` event: stop/none/state transitions are
needed to end or change a track, and blocking them was observed to leave the
music audible but oddly quiet rather than silent.

### Discovery recipe for another chapter

1. With DBHook 0.8.0 installed, call `DBH.Audio.GetRecentPosts(64)` from a mod
   (or attach a read-only logger to `FUN_1406aeca0` and log `param_2`). Reload
   the target checkpoint/chapter so the score posts again.
2. Map a new hash to its name with `DBH.Audio.HashName(name)` / FNV-1 lowercase
   (`event_hashes.tsv`), or read the generated table.
3. Identify the score start by context: a `Music_Play_*`, a music-named
   `Evt_Sd_*`, or an event posted exactly at scene load that is not a known SFX.
4. Add only the play/start hash with `DBH.Audio.AddBlockedEvent(hash)` and turn
   on `DBH.Audio.SetNativeFilter(true)`. Leave stop, mute, fade-out, and state
   events alone; the entry hook cannot stop an already-playing instance, so
   block before the score starts (reload the checkpoint).
5. Test the whole chapter, including cutscenes and menu transitions, then add
   the verified hash to the mod's own list. Do not reuse `kMusicEventIds[]`:
   the Lua ComSoundEvent ID space and the native FNV-1 hash space are different.

The implementation stores native hashes separately from `kMusicEventIds[]` in
`audio_events.h` and the custom blocklist in `audio.cpp`.

### Implemented native filter (0.8.0)

- Version anchors: `audio_post` RVA `0x6AECA0` (27-byte unique signature) and
  `lua_pushlstring` RVA `0x6B3440`; both resolve in `verify_anchors`.
- `dbh_audio_thunk` (`src/DBHook/src/asm/thunks.S`) saves `rcx/rdx/r8/r9`, calls
  `dbh_audio_on_post(EDX)`, restores the registers and stack arguments, and
  either returns 0 or jumps through `g_audio_trampoline`. It tests `AL` (the
  `bool` return), not all of `EAX`.
- The audio-thread path is lock-free: a seqlock-published, sorted custom list
  (max 1024) searched by binary search; optional generated policies
  (`music-play` = 66 hashes, `all-music` = 656); one of 256 ring slots. It never
  calls Lua, allocates, or takes a lock.
- `audio_events.h` is generated from `BigFile_PC.idx` by
  `tools/gen_audio_events.py` (11,564 parseable COM_SOUND_EVENTs, 23 skipped;
  656 music-ish, 66 music-play). The policy excludes
  stop/mute/silence/none/fadeout/fade_out/pause.
- Lua API: `DBH.Audio.IsAvailable`, `HashName`, `AddBlockedEvent`,
  `RemoveBlockedEvent`, `ClearBlockedEvents`, `SetScriptFilter`,
  `SetNativeFilter`, `SetNativePolicy`, `SetMusicMuted`, `IsMusicMuted`,
  `GetStats`, `GetRecentPosts`, `OnPost`. The boot chunk parses tab/newline
  text returned through `lua_pushlstring`; no create-table ABI is needed.
- `DBH._tick` drains up to 32 posts before `OnFrame`, only when an `OnPost`
  subscriber exists. Callbacks run on the Lua thread.
- Hook bit `128` (`kHookAudio`), kill switch `audio_hook` /
  `DBH_AUDIO_HOOK`, and exports `DBHook_AudioAvailable`,
  `DBHook_AudioPostCount`, `DBHook_AudioNativeDropCount`,
  `DBHook_AudioScriptDropCount`.
- Live chapter-1 result (2026-10-20, same target): 490 posts observed,
  **25 native drops** after blocking one frequent hash, with the blocklist and
  filter cleared afterwards. This verified the drop path end to end; a full
  SFX/dialogue/UI/pause regression with a shipped list is still open.
- `SetMusicMuted(true)` is the broad opt-in: it enables the native filter and
  the `music-play` policy, and only falls back to the script-path filter when
  the native hook is unavailable (the script filter runs on every CppCall, so it
  is too expensive to enable alongside a working native hook). That policy
  includes the menu loop
  (`Play_DT_MENU_PGW_BACKGROUND_LP`, `0x9AB9D121`), the credits song and
  diegetic cues, so it is not chapter-scoped. For a chapter block, use the
  custom list.
- Audio configuration is owned by the mod that made the call. When the last
  audio-owning mod is unloaded or reloaded, DBHook resets the filters, policy and
  mute flag and clears the custom list, so removing a mod cannot leave the
  session muted (0.10.1). The mute is not retroactive: it only drops new posts,
  so a cue that was already suppressed stays silent until the game posts a new
  one. A checkpoint written while the mute was active can load silent; recover
  with an earlier checkpoint, a chapter restart, or a new game. See
  `mods/no_music.lua.off`.

---

## 8. Frida reproduction sketch

This is the shape of the proven test, not a production hook. It is
process-local, does not persist, and must be restored or allowed to die with the
process.

```js
const base = Process.getModuleByName("DetroitBecomeHuman.exe").base;

// Engine singleton: zero in the file, initialized at runtime.
const engine = base.add(0x2A17508).readPointer();
const inner  = engine.add(0xD0).readPointer();
const slot   = inner.readPointer().add(0x50);
const orig   = slot.readPointer();

const sig = ['pointer','uint32','pointer','pointer','pointer','pointer','uint32'];
const origFn = new NativeFunction(orig, 'pointer', sig);

const cb = new NativeCallback(function (self, id, a3, a4, a5, a6, a7) {
  if ((id >>> 0) === 0x7F759221) return ptr(0);
  return origFn(self, id, a3, a4, a5, a6, a7);
}, 'pointer', sig);

// Vtable lives in read-only data.
const page = slot.and(ptr('0xfffffffffffff000'));
Memory.protect(page, Process.pageSize, 'rwx');
slot.writePointer(cb);
```

For a read-only logger, use `Interceptor.attach` on `base.add(0x6AECA0)` and
read `args[1].toUInt32()`; do not patch anything until the log has identified
the event.

Production caveats:

- resolve the singleton and vtable at runtime; the heap addresses change per
  process;
- save the original function pointer and keep the `NativeCallback` alive;
- restore the slot on shutdown if the hook is unloaded;
- version-key the whole thing on the target SHA-256;
- test each chapter separately.

---

## 9. Failed and abandoned paths (do not repeat)

These were tried during the investigation and are not viable for the chapter
score as implemented:

- **`SetSoundEvent`:** never called for the chapter score in chapter 0101.
- **`COM_SOUND_MANAGER` `PostEvent_*` Lua methods:** barely used for the score;
  the score is native.
- **`FUN_1406b33a0` behind `PostEvent_OnSoundComponent`:** decompiles to a
  script-variable/refcount setter, not a sound post. Hooking it does not catch
  the score.
- **`SetUserMusicVolume(0)`:** returns `ok=true`, getters read 0, no audible
  change.
- **`CustomizeBusMixing("Music", 0, 0, 0)`:** returns `ok=true`, no audible
  change. The bus name did not resolve to the score's bus.
- **A dedicated Music aux bus / music RTPC:** not found in the BigFile metadata;
  the 128 aux buses are room/reverb zones, and the 119 RTPCs contain no
  music-volume control.
- **Blocking `Music_Set_State_*` at the Lua layer:** does not stop an
  already-playing bed; it can make the score quiet and inconsistent instead of
  silent.
- **The wrapper's hardcoded exception IDs:** they are not a music list and were
  not used as one.

The one path that worked was the native inner post slot described above.

---

## 10. Incidental finding: mod-loader poll at high FPS

This is unrelated to audio, and it is **not** the in-game scan-mode hitch. It is
a real mod-loader issue found while testing the native hook.

The mod loader is polled from `LuaBridgeOnFrame`
(`src/DBHook/src/lua/lua_bridge.cpp:1039`):

```cpp
// Hot reload: every mod_poll_ms of wall-clock time, pick up mods added,
// changed, or removed on disk.
if (poll_ms != 0 && GetTickCount64() >= g_last_mod_poll_ms + poll_ms) {
  g_last_mod_poll_ms = GetTickCount64();
  PollMods(g_main_state);
}
```

`mod_poll_ms` defaults to `1500` (`src/DBHook/src/lua/lua_bridge.cpp`,
`ModPollMs`), so a change on disk is picked up within roughly 1.5 s regardless of
frame rate, and `mod_poll_ms=0` disables polling. Before 0.9.0 the interval was
`120` frames, which at the 133-1286 fps of a live run meant a scan every
100-900 ms. That measurement is why the timer is now wall-clock.

Each `ScanMods` enumerates the `mods\*.lua` directory with
`FindFirstFileW`/`FindNextFileW` and compares mtime+size. For a changed or new
mod it also:

- calls `ClearModCallbacks` and `WriteStateFile`;
- runs `RunOneMod` synchronously on the game thread, which loads and executes
  the Lua chunk inline.

A scan is still directory I/O and an inline reload still runs on the game
thread, so it can produce a visible hitch with many mods, antivirus scanning the
folder, or a mod that does file I/O in `DBH.OnFrame` - but it no longer scales
with frame rate.

This finding does **not** explain the separate in-game scan-mode delay. That
hitch has not been isolated. Start with `DBH_NO_MODS=1` and a 60 fps cap; then
compare DBHook with no mods, enable mods one at a time, test uncapped vs capped
FPS, and finally test with the `CppCall` hook disabled through the hook mask.
The planned `DBH.Perf` read-only helpers are intended to make that comparison
easier (`docs/dbh-namespace.md`).

**Fixed in 0.9.0:** the poll is wall-clock based - `mod_poll_ms`
(`GetTickCount64`, default 1500 ms, `0` disables) replaces the fixed frame
count, so the scan frequency no longer scales with frame rate. Longer term,
directory enumeration could move to a worker that marshals only the actual Lua
load/execute to the Lua thread; that part is still open.

See `docs/hooks.md` S8 and S10 for the loader description and limitations.

---

## 11. Open work

1. **Integrate the native block into DBHook.** Add a version-keyed native hook
   at the engine vtable `+0x50` slot (or detour the outer `FUN_1406aeca0`),
   resolve `DAT_142a17508` at runtime, and add a separate native-hash list.
   The Frida patch is only a proof. The planned Lua/API shape is in
   `docs/dbh-namespace.md`.
2. **Discover per-chapter score events.** Use the recipe in S7; do not ship
   `0x7F759221` as a global mute. Add a table keyed by chapter/scene if the
   events are stable.
3. **Keep stop/state transitions alive.** The native filter should follow the
   same policy as `ShouldDropSoundEvent`: drop play/start music only, allow
   stop/mute/silence/none/fade-out/pause.
4. **Mod poll timing - done in 0.9.0.** The fixed 120-frame interval is now the
   wall-clock `mod_poll_ms` (S10). Directory enumeration still runs on the game
   thread; moving it to a worker is open.
5. **Resolve `CustomizeBusMixing` later if useful.** The bus-name lookup at
   engine vtable `+0x98` and inner `+0xD0` is documented here, but the valid
   music bus name is still unknown.

---

## 12. Provenance and confidence

- **Observed in code:** `FilterPostComSoundEvent`, `IsMusicEventId`,
  `IsMusicEventName`, `IsMusicStopName`, `ShouldDropSoundEvent`,
  `kMusicEventIds`, and the mod-scan poll.
- **Observed in Ghidra:** `FUN_1409f0df0`, `FUN_1406aeca0`,
  `FUN_1406af9a0`, `FUN_1409f26c0`, and the engine vtable slots.
- **Observed live with Frida:** the runtime engine pointer, vtable addresses,
  native event hashes, the `Music_Play_Hostage` post at checkpoint reload, and
  the successful block.
- **Inferred, not fully recovered:** the exact native caller of the chapter
  score, the purpose of the wrapper's 16 exception IDs, and the inner post
  handler's implementation. The inner handler was only observed, not
  decompiled.
- **Not verified:** other chapters, cutscenes, the end-credits song, and whether
  returning 0 from the inner post has side effects outside chapter 0101.

If a future build changes the SHA-256, none of the native addresses should be
trusted without re-resolution.
