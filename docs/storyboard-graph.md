# Storyboard graph (chapter transitions)

How Detroit: Become Human decides which chapter plays next, and how
`mods/skip_chapters.lua` rewrites that decision in the live session.

Everything here was recovered from the shipped BigFile archives, not guessed.
The two scripts involved are:

| script | BigFile entry | file id | what it is |
|---|---|---|---|
| `Storyboard map` | 371468 | — | the graph itself: one node per transition |
| `Storyboard` | 460be1ff33d7fd4d | — | drives `Storyboard map`, holds `fSaveChapter` |

Decompiled copies live in `out/scripts/`:

- `out/scripts/abfe00b78cde8753_Storyboard_map.lua`
- `out/scripts/460be1ff33d7fd4d_Storyboard.lua`

Line numbers below refer to the decompiled `Storyboard map`.

## How a transition happens

`Storyboard map` is a template with a `nodes` table. It runs on the Lua
scheduler, not in a fixed frame order, so the only reliable hooks are the
individual `SCRIPT_BLOCK_N.Run` functions.

1. `SCRIPT_BLOCK` (line 204) reads the *current* scene game object out of
   variable `80dd098c-23c9-4834-ab6c-98bcd642ecb7`, takes its label, and stores
   that string in `c8f50cd4-721b-4fe0-ad18-711783f797e8`.
2. `IF_8` / `IF_19` / `IF_27` pick a branch. `IF_27` short-circuits to
   `SCRIPT_BLOCK_107` when the build's TitleID is `INTERRO`.
3. `["Scene Switch"]` (line 824) switches on the **current scene GO** and runs
   the block responsible for "what comes after this scene".
4. That block publishes the next scene by calling
   `SetVariableGameObject("102e58d5-e6c3-4a37-8799-f387e6dcdcb8", <scene GO>,
   <holder>)`, usually followed by `SetSteamRichPresence("steam_display",
   "#ChapterNN")`.

So a redirect is always the same shape: let the block do its normal work, then
overwrite `102e58d5-…` with a different scene GO before the engine reads it.

## Variable holder

`GO_6fa4ea80cd0e2183` is the holder the storyboard uses for
`102e58d5-e6c3-4a37-8799-f387e6dcdcb8`. The holder is indexed by the node's
instance `_context` (normally `""`), which is why the wrappers do
`holder[instance._context or ""]`.

## Scene table

Authoritative, from the `GAME_OBJECT_GROUP` "Scenes" record: BigFile entry
`298`, file `1214`. Record layout:

```
<u64 tag LE> <83 BC 78 52> <00> <u32 name-length LE> <ascii name>
```

```python
i = data.find(b"\x83\xBC\x78\x52")
length = struct.unpack_from("<I", data, i + 5)[0]
name   = data[i + 9 : i + 9 + length]
tag    = struct.unpack_from("<Q", data, i - 8)[0]
```

| GO | scene label | chapter |
|---|---|---|
| `GO_ca772b207ab39d6c` | `0101 Hostage` | The Hostage |
| `GO_e12ade4a54496728` | `0101K Alice - Part 1 (Sav Shop)` | The Opening |
| `GO_13fae23a56277b7e` | `0101M The Painter - District` | Shades of Color |
| `GO_772f3e855764c0f1` | `0101M The Painter - District NO NPC` | (variant) |
| `GO_6500e9b1c7071401` | `0102K Alice - Part 2 (Todd House)` | A New Home |
| `GO_240c220438eeeb93` | `0102M The Painter - Carl House` | The Painter |
| `GO_48fad41b506f9882` | `0201C Teammates` | Partners |
| `GO_f8d0c778f18f7439` | `0201K Dark Night` | Stormy Night |
| `GO_1b5c9f2514e09f9b` | `0201M Broken` | Broken |
| `GO_3fe48b853c100d21` | `0301M Mass Grave` | From The Dead |
| `GO_6a67bbe0444d76c0` | `0301K Fugitives` | Fugitives |
| `GO_3f387c3e637e8652` | `0301C Police Works` | Police Works |
| `GO_306a76cd5493681e` | `0401C The Interrogation` | The Interrogation |
| `GO_b5e868bf98b6869b` | `0401K On The Run` | On The Run |
| `GO_be5fa7762844ee14` | `0501C The Nest` | The Nest |
| `GO_86ee116299e7cbcb` | `0501K Zlatko` | Zlatko |
| `GO_bcb1b810ec6cf000` | `0501M Jericho` | Jericho |

## The game's own chapter numbering

Taken from `SetSteamRichPresence("steam_display", "#ChapterNN")`, which is the
numbering the Steam overlay shows. Note it is **not** the chapter-select order:
the build groups The Interrogation before Fugitives and From The Dead.

| # | chapter | block that publishes it | scene |
|---|---|---|---|
| 01 | The Hostage | (`#Chapter01` not emitted) | `0101 Hostage` |
| 02 | The Opening | `SCRIPT_BLOCK_149` | `0101K` |
| 03 | Shades of Color | `SCRIPT_BLOCK_150` | `0101M District` |
| 04 | A New Home | `SCRIPT_BLOCK_151` | `0102K` |
| 05 | The Painter | `SCRIPT_BLOCK_152` | `0102M` |
| 06 | Partners | `SCRIPT_BLOCK_153` | `0201C` |
| 07 | Stormy Night | `SCRIPT_BLOCK_154` | `0201K` |
| 08 | Broken | `SCRIPT_BLOCK_155` | `0201M` |
| 09 | The Interrogation | `SCRIPT_BLOCK_156` | `0401C` |
| 10 | Fugitives | `SCRIPT_BLOCK_157` | `0301K` |
| 11 | From The Dead | `SCRIPT_BLOCK_158` | `0301M` |
| 12 | Police Works | `SCRIPT_BLOCK_159` | `0301C` |
| 13 | On The Run | `SCRIPT_BLOCK_160` | `0401K` |

`SCRIPT_BLOCK_176` contains the literal string `#Chapte29` — a typo in the
shipped data, not an extraction error.

## `["Scene Switch"]` dispatch

Keyed by the **current** scene GO:

```
0101 Hostage      -> SCRIPT_BLOCK_10   -> GO_e12ade4a54496728 (The Opening)
0101K Sav Shop    -> SCRIPT_BLOCK_57
0101M District    -> SCRIPT_BLOCK_54
0102K Todd House  -> SCRIPT_BLOCK_58
0102M Carl House  -> SCRIPT_BLOCK_56
0201C Teammates   -> SCRIPT_BLOCK_13   -> GO_f8d0c778f18f7439 (Stormy Night)
0201K Dark Night  -> SCRIPT_BLOCK_14
0201M Broken      -> IF_10
0401C Interrog.   -> IF_9
0301K Fugitives   -> "Script Box_66"
0301M Mass Grave  -> SCRIPT_BLOCK_18   -> GO_3f387c3e637e8652 (Police Works)
0301C Police Wks  -> IF_11
0401K On The Run  -> SCRIPT_BLOCK_21
0501C The Nest    -> SCRIPT_BLOCK_23
0501M Jericho     -> SCRIPT_BLOCK_20
0501K Zlatko      -> SCRIPT_BLOCK_61
Default           -> SCRIPT_BLOCK_9
```

## The skip targets

### Hostage -> Partners

`SCRIPT_BLOCK_10` (line 212) publishes `GO_e12ade4a54496728` (The Opening) and
runs `SCRIPT_BLOCK_149` (`#Chapter02`). We let it run, then republish
`GO_48fad41b506f9882` (`0201C Teammates`, `#Chapter06`).

That single write skips **The Opening, Shades of Color, A New Home and The
Painter** — four chapters, exactly as requested.

### From The Dead -> Police Works

This one is not a single block you would guess. The chain is:

```
Broken (0201M)
  -> IF_10   bool e1fb6840-6c99-4b31-892a-52446493045f on GO_15d77ed32e94a855
             (the "Interrogation unlocked" gate, engine-written)
       true  -> SCRIPT_BLOCK_15  -> 0401C The Interrogation -> Scene Switch -> IF_9
       false -> IF_9
  -> IF_9    expression -5604105964615351032 on GO_a341108fbcba1368
             (the "Kara branch still alive" gate)
       true  -> SCRIPT_BLOCK_16  -> 0301K Fugitives -> Scene Switch -> "Script Box_66"
       false -> "Script Box_66"
  -> "Script Box_66"   writes TitleID (fa963693-…) then SWITCH_5
  -> SWITCH_5          Default -> SCRIPT_BLOCK_17
                       PREV00001 / PREV00002 -> SCRIPT_BLOCK_146  (preview builds)
  -> SCRIPT_BLOCK_17   publishes GO_3fe48b853c100d21 (0301M Mass Grave)
                       -> SCRIPT_BLOCK_128 (harmless transition flag)
                       -> SCRIPT_BLOCK_158 (#Chapter11)
```

`GO_3fe48b853c100d21` appears in the whole map exactly twice: as the value at
line 559 inside `SCRIPT_BLOCK_17.Run`, and as a `["Scene Switch"]` case key at
line 860. So **`SCRIPT_BLOCK_17` is the only writer**, and it has exactly one
caller (`SWITCH_5` Default), which has exactly one caller (`Script Box_66`),
which has exactly two callers (`IF_9` else-branch and the `[0301K Fugitives]`
case). Every retail route therefore passes through it:

| Connor | Kara | route to `SCRIPT_BLOCK_17` |
|---|---|---|
| fails | dies | Broken -> `IF_10` false -> `IF_9` false -> `Script Box_66` |
| fails | lives | Broken -> `IF_10` false -> `IF_9` true -> Fugitives -> `Script Box_66` |
| wins | dies | Broken -> `IF_10` true -> Interrogation -> `IF_9` false -> `Script Box_66` |
| wins | lives | Broken -> Interrogation -> `IF_9` true -> Fugitives -> `Script Box_66` |

After From The Dead the storyboard continues via the `[0301M Mass Grave]` case
to `SCRIPT_BLOCK_18`, which publishes `GO_3f387c3e637e8652` (Police Works) and
runs `SCRIPT_BLOCK_159` (`#Chapter12`). So Police Works is the natural
successor, and redirecting `SCRIPT_BLOCK_17` lands the player exactly where
playing the chapter would have.

`SCRIPT_BLOCK_17` itself publishes `#Chapter11`; the mod re-runs
`SCRIPT_BLOCK_159` afterwards so the Steam overlay shows `#Chapter12`.

### Blocks that are *not* From The Dead

`SCRIPT_BLOCK_107`, `SCRIPT_BLOCK_45`, `SCRIPT_BLOCK_72` and
`SCRIPT_BLOCK_146` also write a scene variable, but they write
`GO_43b016967f223e11` — the **front-end MENU** scene (entry 368582, which holds
`Chloe`, `FirstBoot`, `GUI EXTRAS`). They are locked-chapter / demo bail-outs
(`PGWHO`, `PGWDEMO`, `INTERRO`, `CHUNK`, `PREV0000x`). Redirecting them would
hijack genuine return-to-menu paths, so they are deliberately untouched.

## Kara's gun/window flags

Skipping A New Home removes the only place the pistol and the window are
normally obtained. The two flags live on `GO_15d77ed32e94a855`:

| flag | GUID | reads |
|---|---|---|
| gun found | `ce551839-a859-415d-a671-0687d80ce7cc` | `fGoUpstairs.IF.Test`, `fCorridorHide`, `fToddEncounters`, `Telemetry` |
| window opened | `b9af348e-455a-4f4c-a8c0-fbcb62eb8759` | `fThoughtManager.IF_4`, A New Home `zAliceRoomWindow` / `zAliceRoomTalkTent` |

No normal script writes either GUID — their only writer is the shipped debug
cheat menu (`fCheatsManager`, entry 156763 chunk 62, template
`2d946de8-b749-44b5-b25d-85c2a957f6ff`), which is exactly what the mod
reproduces: `SetVariableBool(<guid>, true, GO_15d77ed32e94a855[""])`.

The mod seeds them on the transition into Stormy Night (`SCRIPT_BLOCK_13`),
then re-asserts every 60 frames for 600 frames because
`GC_RESTORE_FROM_SAVE_CONTROLLER` can swap the variable container late in the
transition. A chapter watch repeats the write whenever `0201K Dark Night`
becomes live, which also covers chapter select and save loads.

### The `6d2490a7` trap

`6d2490a7-fe67-4bdc-ba6d-0c946dbce199` sits right next to the two real flags in
`fCheatsManager` and looks like "the" flag. It is not: every write to it is
`SetVariableString`, and the values are the cheat menu's own labels
(`"00 - GM 0101KGunFound - TRUE"`, `"01 - SKIP INTRO"`, …). Writing a bool into
it does nothing and produces no error — which is exactly how an earlier version
of this mod appeared to work while having no effect.

## Verification hook

`DBH.Game.GetChapterId()` returns the scene label from the table above. The mod
uses it for three things:

- a **tripwire**: if a chapter in the "should have been skipped" set ever goes
  live, it logs one `SKIP: TRIPWIRE …` line instead of failing silently;
- the Stormy Night fallback for the Kara flags;
- the status line.

Each redirect also reads `102e58d5-…` back after writing it, so `verified=false`
in the log means the write did not stick — the signal that was missing when the
redirect was pointed at the wrong block.

## Reproducing the recon

```powershell
$py = 'C:\msys64\ucrt64\bin\python.exe'
@'
import sys
sys.path.insert(0, r"tools/qdlua")
from bigfile import BigFile
import lua51_decomp
bf = BigFile(r"game/BigFile_PC.idx")
data = bf.read(bf.entries[371468])
txt = lua51_decomp.decompile(data)
open("storyboard_map.lua", "w", encoding="utf-8").write(txt)
bf.close_archives()
'@ | & $py -
```

## Template lifetime (why the wrappers must be re-installed)

The "Storyboard map" template is **not** a boot-time singleton. The engine
recreates it (and re-populates its nodes) when a chapter is entered, which
drops every `node.Run` wrapper a mod installed. Observed on 2026-11-01:

```
20:55:55 SKIP: From The Dead -> Police Works -> 0301C Police Works (#1 ok=true verified=true)
20:56:12 SKIP: template has no nodes (create_template)   <- new template, wrappers gone
21:05:23 SKIP: TRIPWIRE '0301M Mass Grave' (From The Dead) went live
```

The redirect fired, verified, and then the engine threw the wrapper away before
the actual transition nine minutes later, so the original `SCRIPT_BLOCK_17`
ran and carried the player into From The Dead.

Rules that follow from this:

* Never latch a "patched" boolean and stop looking. Verify the live node table
  every frame and re-install when a marker is missing. `patch_redirect` and
  `patch_flags` are idempotent (each node carries `__skip_redirect` /
  `__skip_flags`), so the check costs a couple of table lookups.
* `QDR[TEMPLATE_UUID]` may be a different table after a chapter change; compare
  identity and log when it moves.
* Instances can carry their own `nodes` table, so wrap
  `QDR.Luna._create_template_instance` too.
* `_create_template` fires *before* `tbl.nodes` exists. Treat that callback as a
  hint only; the frame loop is what actually installs the patch.
* A redirect firing early in a chapter does not mean it will still be in place
  at the transition. Always confirm with `SKIP: From The Dead -> Police Works`
  immediately before the chapter label changes.
