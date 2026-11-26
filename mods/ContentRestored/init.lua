-- ContentRestored: restore two choice unlocks that shipped content never grants.
--
-- 1) Police Works, "Waiting For Hank" - THANKS
--    A choice record carries three condition slots, in file order: Visible,
--    Default, Locked. THANKS ships with Visible=true, Default=true and
--    Locked=(bHankHelpedInterrogation)==false, so it is always visible and
--    permanently greyed out: nothing in normal play writes the flag (only the
--    "CrossScene 01" debug cheat does). The flag is declared by the Police
--    Works bank and lives on GO_d219b70d2142240, which does not exist in The
--    Interrogation, so the write has to happen in Police Works. The mod latches
--    the branch the game itself uses for Hank's intervention (topJauge_Hanksave)
--    and keeps the outcome in mods/ContentRestored/state.cfg as "hanksave", so a
--    session boundary cannot lose it. The value is cleared when The Interrogation
--    starts, which is the only place a replay can reset it: the conclusion switch
--    is reused by later steps (TopStressTo50, ...), so their values say nothing
--    about the rescue.
--
-- 2) Russian Roulette, Amanda's garden - DEVIANT
--    CHOICE02_DEVIANT ships locked by GM 0501CRuppertIDFound == false. That
--    global is read by the garden sequence but never written: the fake ID clue
--    in The Nest (zShelterCardID) only sets its scene-local "examined" flag,
--    while the diary (zShelterPoster) and the RA9 signs (zShelterWritings)
--    both set their cross-scene GM. The mod adds that missing write when the
--    ID clue reports examined, on the shared GM holder GO_15d77ed32e94a855
--    like the other clues, and remembers it in state.cfg as "rupertid". The
--    engine persists the global with the save; the remembered bit only restores
--    it when the loaded save predates the clue (chapter select, older checkpoint).
--
-- Neither restore patches a SEQUENCE or replaces a shipped script: both add
-- just the write the content is missing, and both only act in the chapter that
-- can observe the outcome. No unconditional unlock is installed.
--
-- This file is the entry point of a folder mod: every .lua under
-- mods\ContentRestored runs under the same mod name ("ContentRestored").

local CHAPTER_INTERRO = "0401C The Interrogation"
local CHAPTER_POLICE = "0301C Police Works"
local CHAPTER_NEST = "0501C The Nest"
local CHAPTER_GARDEN = "0601C Russian Roulette"

-- DBH.Game.GetChapterId()/GetSceneName() report the chapter of the last save
-- path, not the live scene (game_state.cpp only updates them when the save
-- system writes Game/Chapters/... or Game/Checkpoints/...), so they lag by a
-- whole chapter. Read GM strSceneName instead: the storyboard writes it to the
-- label of the scene it launches.
local SCENE_VAR = "e0ceec34-3cc2-4ae8-b5b2-bd7477dc9fed" -- GM strSceneName
local SCENE_OBJ = "GO_4d4a19cbbd3d106e"                  -- storyboard variable holder

-- Interrogation switch (ZInterrogationDoor). It holds one branch name at a
-- time: the room choice being played before the conclusion, then the
-- conclusion result. HANK_BRANCH is the "Hank saves Connor" case, the only one
-- that means the intervention happened.
local SWITCH_VAR = "b75dfad0-7e30-45d7-8601-73294d43731c"
local SWITCH_OBJ = "GO_2e6ee68a2ba03afa"
local HANK_BRANCH = "topJauge_Hanksave"

local FLAG = "5585cafa-d839-433c-b476-decbae0b0b6f"       -- bHankHelpedInterrogation
local POLICE_OBJ = "GO_d219b70d2142240"                   -- Police Works variable holder

-- The Nest: zShelterCardID sets CLUE_VAR when the fake ID movie ends; the
-- garden reads ID_FLAG through the shared cross-scene GM holder.
local CLUE_VAR = "028d2932-438c-4e98-984c-8077e5feb8d0"   -- "CardID examined"
local CLUE_OBJ = "GO_7fef79180c4315de"
local ID_FLAG = "ff98405d-b412-4ddf-b370-1e0ee264747e"    -- GM 0501CRuppertIDFound
local GM_OBJ = "GO_15d77ed32e94a855"                      -- cross-scene GM holder

-- Do not touch the Police Works variable container while the chapter is still
-- loading: the engine rebuilds it during the transition (docs/dbh-namespace.md
-- 4.1). The desk conversation only becomes available long after entry, so a
-- short settle delay costs nothing. A nil read means "not built yet".
local SETTLE_FRAMES = 120 -- ~2 s at 60 fps

local CFG_NAME = "ContentRestored/state.cfg"
local CFG_HEADER = table.concat({
  "-- ContentRestored state",
  "-- hanksave = true when Hank intervened in The Interrogation.",
  "-- rupertid = true when the fake ID clue was examined in The Nest.",
  "-- Written by the mod; delete the file to forget both outcomes.",
}, "\n")

local function log(message)
  DBH.Log("ContentRestored: " .. message)
end

-- Persisted outcome. DBH.Config coerces values to the type of the default, so
-- an edited file cannot turn this into a string or number. When the API is
-- missing the mod still works for the session, it just forgets on quit.
local state = { hanksave = false, rupertid = false }
local have_config = DBH.Config and DBH.Config.Load and DBH.Config.Save
if have_config then
  local ok, loaded = pcall(DBH.Config.Load, CFG_NAME,
      { hanksave = false, rupertid = false }, CFG_HEADER)
  if ok and type(loaded) == "table" then
    state.hanksave = loaded.hanksave == true
    state.rupertid = loaded.rupertid == true
  end
end

local function save_state()
  if not have_config then
    return
  end
  local ok, saved = pcall(DBH.Config.Save, CFG_NAME, state, CFG_HEADER)
  if not ok or saved == false then
    log("could not save " .. CFG_NAME)
  end
end

local V = DBH.Game and DBH.Game.Vars
if not (DBH.OnFrame and V and V.GetString and V.GetBool and V.SetBool) then
  log("DBH.OnFrame/DBH.Game.Vars missing; nothing restored")
  return
end

local last_scene = nil
local police_frames = 0
local garden_frames = 0
local thanks_reported = nil      -- last value whose write was logged
local thanks_failed = false      -- this visit already reported a failed write
local rupert_reported = false    -- this visit already reported a restore attempt
local nest_state = "waiting"     -- "waiting" | "written" | "failed"

local function set_hank_helped(value, branch)
  if state.hanksave == value then
    return
  end
  state.hanksave = value
  save_state()
  if value then
    log("Hank intervened (" .. branch .. "); saved")
  else
    log("Hank intervention cleared (" .. branch .. ")")
  end
end

local function watch_conclusion()
  local ok, value = pcall(V.GetString, SWITCH_VAR, SWITCH_OBJ)
  if not ok or type(value) ~= "string" or value == "" then
    return -- no decision yet; an empty switch must not erase a saved outcome
  end
  -- The switch is reused by later conclusion steps (TopStressTo50 and friends),
  -- so a non-intervention value says nothing about the rescue. Latch only; the
  -- outcome is cleared when the chapter starts, which is where a replay resets.
  if value == HANK_BRANCH then
    set_hank_helped(true, value)
  end
end

-- Keep the engine flag equal to the observed outcome, in both directions. The
-- write is only attempted once the container answers, and it retries on later
-- frames if the engine dropped it (scene reload, save restore).
local function reconcile_thanks()
  local ok, current = pcall(V.GetBool, FLAG, POLICE_OBJ)
  if not ok or current == nil then
    return -- container not built yet
  end
  if current == state.hanksave then
    return
  end
  local wrote, result, why = pcall(V.SetBool, FLAG, POLICE_OBJ, state.hanksave)
  if wrote and result ~= false then
    if thanks_reported ~= state.hanksave then
      thanks_reported = state.hanksave
      log("bHankHelpedInterrogation = " .. tostring(state.hanksave))
    end
  elseif not thanks_failed then
    thanks_failed = true
    log("could not write bHankHelpedInterrogation: " .. tostring(why or result))
  end
end

local function remember_rupert_id(reason)
  if state.rupertid then
    return
  end
  state.rupertid = true
  save_state()
  log("rupertid=true (" .. reason .. "); saved")
end

-- The fake ID is the one clue whose script never writes its cross-scene GM.
-- Mirror what the diary and RA9 clues do: set it once the clue reports
-- examined, on the same shared holder, and remember it in state.cfg.
local function watch_clue()
  local ok, examined = pcall(V.GetBool, CLUE_VAR, CLUE_OBJ)
  if not ok or examined ~= true then
    return
  end
  local ok2, current = pcall(V.GetBool, ID_FLAG, GM_OBJ)
  if not ok2 or current == nil then
    return
  end
  if current == true then
    if nest_state == "waiting" then
      nest_state = "written"
      log("fake ID clue examined; GM 0501CRuppertIDFound already set")
    end
    remember_rupert_id("clue already set")
    return
  end
  local wrote, result, why = pcall(V.SetBool, ID_FLAG, GM_OBJ, true)
  if wrote and result ~= false then
    if nest_state ~= "written" then
      nest_state = "written"
      log("fake ID clue examined; GM 0501CRuppertIDFound = true")
    end
    remember_rupert_id("clue examined")
  elseif nest_state ~= "failed" then
    nest_state = "failed"
    log("could not write GM 0501CRuppertIDFound: " .. tostring(why or result))
  end
end

-- The garden only reads the clue flag. If the save the player loaded predates
-- the clue (chapter select, older checkpoint), re-apply the remembered value so
-- CHOICE02_DEVIANT still unlocks. A flag found set without a remembered value
-- means the clue was examined before this mod existed: adopt it.
local function reconcile_rupert()
  local ok, current = pcall(V.GetBool, ID_FLAG, GM_OBJ)
  if not ok or current == nil then
    return
  end
  if current == true then
    remember_rupert_id("garden sees the clue set")
    return
  end
  if not state.rupertid then
    return
  end
  local wrote, result, why = pcall(V.SetBool, ID_FLAG, GM_OBJ, true)
  if wrote and result ~= false then
    if not rupert_reported then
      rupert_reported = true
      log("GM 0501CRuppertIDFound restored from " .. CFG_NAME)
    end
  elseif not rupert_reported then
    rupert_reported = true
    log("could not restore GM 0501CRuppertIDFound: " .. tostring(why or result))
  end
end

log("loaded; hanksave=" .. tostring(state.hanksave) ..
    " rupertid=" .. tostring(state.rupertid) ..
    (have_config and " (persisted)" or " (session only)"))

DBH.OnFrame(function()
  local ok, scene = pcall(V.GetString, SCENE_VAR, SCENE_OBJ)
  if not ok or type(scene) ~= "string" or scene == "" then
    return -- main menu / between scenes; keep the last known scene
  end

  if scene ~= last_scene then
    last_scene = scene
    police_frames = 0
    garden_frames = 0
    thanks_failed = false
    rupert_reported = false
    nest_state = "waiting"
    log("scene=" .. scene)
    -- A new interrogation run invalidates the previous outcome. Clearing here
    -- (not on every non-intervention branch) keeps a replay that fails the
    -- rescue locked without erasing a result the switch has since overwritten.
    if scene == CHAPTER_INTERRO then
      set_hank_helped(false, "chapter start")
    elseif scene == CHAPTER_POLICE then
      log("Police Works entered; bHankHelpedInterrogation wants " ..
          tostring(state.hanksave))
    elseif scene == CHAPTER_GARDEN then
      log("Russian Roulette entered; rupertid=" .. tostring(state.rupertid))
    end
  end

  if scene == CHAPTER_INTERRO then
    watch_conclusion()
  elseif scene == CHAPTER_POLICE then
    police_frames = police_frames + 1
    if police_frames > SETTLE_FRAMES then
      reconcile_thanks()
    end
  elseif scene == CHAPTER_NEST then
    watch_clue()
  elseif scene == CHAPTER_GARDEN then
    garden_frames = garden_frames + 1
    if garden_frames > SETTLE_FRAMES then
      reconcile_rupert()
    end
  end
end)
