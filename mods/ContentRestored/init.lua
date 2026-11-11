-- ContentRestored: unlock the Police Works "Waiting For Hank" THANKS choice.
--
-- The THANKS choice record carries three condition slots. The game gates the
-- DESK option with slot A, and the shipped THANKS record leaves slot A empty
-- (no availability condition) while putting `(bHankHelpedInterrogation) ==
-- (false)` in slot C. Nothing ever sets the flag, so that condition is always
-- true and THANKS is offered on every run.
--
-- This mod fills THANKS slot A with the bank's *node* for
-- `(bHankHelpedInterrogation) == (true)` (the sibling of the node in slot C),
-- and also swaps slot C to the same node so both slots agree.
-- Nothing on disk is modified.
--
-- The offset form is required: the parser reads the ids 4 bytes at a time, so a
-- contiguous 17-byte pattern rule can never match. See docs/sequence-patch.md
-- for the entry layout and the verification rules.
--
-- This file is the entry point of a folder mod: every .lua under
-- mods\ContentRestored runs under the same mod name ("ContentRestored"), and
-- unloading/renaming the folder releases the rules below.

local ENTRY_SIZE = 177086         -- fileID 10168, uncompressed entry size

-- THANKS record (choice table count 4 @0x538e, name length @0x5467, record
-- 0x5491):
--   +8  slot A flag (already 1)   +9  slot A payload: alias id + condition id
--   +25 slot B flag (1, empty)    +43 slot C flag (1)
--   +44 slot C payload: alias id + condition id
local SLOT_A_OFFSET = 0x549A      -- 16-byte slot A payload (shipped: zeros)
local SLOT_C_ID_OFFSET = 0x54C5   -- 8-byte condition id in slot C

local ALIAS = "f65f9b15b5a649a9"            -- "Expressions - Alias" namespace
local SHIPPED_ID = "9b02d3a93db84d84"       -- node: bHankHelpedInterrogation == false
local LIVE_ID = "5cd47534348169c0"          -- node: bHankHelpedInterrogation == true
local EMPTY_SLOT = string.rep("00", 16)

-- The ids are *nodes* in the bank expression graph (tag 89 73 41 fd 08), not
-- bare expressions: the slot's first id names the alias container and the
-- second is resolved inside it. The two nodes are siblings - same record shape,
-- same child slot - and their child expressions are `== (false)` and
-- `== (true)` respectively.
if DBH.Sequence.Patch(ENTRY_SIZE, SLOT_A_OFFSET, EMPTY_SLOT, ALIAS .. LIVE_ID) then
  DBH.Log("ContentRestored: SEQUENCE 10168 THANKS availability condition enabled")
else
  DBH.Log("ContentRestored: could not register the THANKS availability rule")
end

if DBH.Sequence.Patch(ENTRY_SIZE, SLOT_C_ID_OFFSET, SHIPPED_ID, LIVE_ID) then
  DBH.Log("ContentRestored: SEQUENCE 10168 THANKS slot C condition inverted")
else
  DBH.Log("ContentRestored: could not register the THANKS slot C rule")
end

-- The game never writes bHankHelpedInterrogation during normal play (only the
-- "CrossScene 01" debug cheat does). `bHankHelpedInterrogation` is declared by
-- the Police Works scene bank (GAME_OBJECT_GROUP 739 / fileID 4577) and only
-- exists once that scene is loaded: a write from The Interrogation's scripts
-- is silently ignored, which is why the earlier in-script flag write never
-- showed up. So the value is carried across the chapter boundary in mod state
-- instead: watch the interrogation's own conclusion switch for the branch the
-- game uses for Hank's intervention, then write the flag in Police Works, where
-- the variable is known.
--
-- The write is verified with a readback instead of trusting SetBool: the bridge
-- reports success whenever the engine call does not throw, and the scene
-- rebuilds its variable container while a chapter loads. The watcher therefore
-- keeps checking for the whole chapter, rewrites if the value drifts, and only
-- logs a stable value once GetBool agrees.
--
-- Writing every Police Works entry (true or false) also makes replays
-- deterministic: an interrogation run without the intervention clears a stale
-- `true` from an earlier run in the same save. Loading Police Works directly
-- (chapter select) after leaving the chapter is left untouched.
local CHAPTER_INTERRO = "0401C The Interrogation"
local CHAPTER_POLICE = "0301C Police Works"

-- DBH.Game.GetChapterId()/GetSceneName() return the chapter of the last save
-- path, not the live scene: game_state.cpp only updates them when the save
-- system writes Game/Chapters/... or Game/Checkpoints/... . During normal play
-- the value can stay on the previous chapter while the next one is already
-- running, so the watcher never saw Police Works. Read GM strSceneName
-- directly instead; the storyboard sets it to the label of the scene it
-- launches ("0401C The Interrogation", "0301C Police Works"). The save-path
-- chapter is kept only for the diagnostic log line.
local SCENE_VAR = "e0ceec34-3cc2-4ae8-b5b2-bd7477dc9fed" -- GM strSceneName
local SCENE_OBJ = "GO_4d4a19cbbd3d106e"                  -- storyboard variable holder

local SWITCH_VAR = "b75dfad0-7e30-45d7-8601-73294d43731c" -- conclusion branch string
local SWITCH_OBJ = "GO_2e6ee68a2ba03afa"                  -- ZInterrogationDoor object
local HANK_BRANCH = "topJauge_Hanksave"                   -- Hank intervenes for Connor
local RESET_BRANCH = "ResetCloth_Hank"                    -- conclusion (re)starts

local FLAG = "5585cafa-d839-433c-b476-decbae0b0b6f"       -- bHankHelpedInterrogation
local POLICE_OBJ = "GO_d219b70d2142240"                   -- Police Works variable holder

-- Do not touch the variable container while Police Works is still loading: the
-- engine rebuilds it during the transition (docs/dbh-namespace.md 4.1). The
-- sequence itself only streams about 12 s after chapter entry, so a short
-- settle delay is free. Reads stay on every frame; GetBool returning nil is
-- treated as "not there yet" and keeps the write back a little longer.
local WRITE_SETTLE_FRAMES = 180
local WRITE_RETRY_FRAMES = 15
local NIL_DISARM_FRAMES = 120

local last_scene = nil
local nil_frames = 0
local armed = false
local hank_helped = false
local police_frames = 0
local stable_value = nil
local last_write_frame = -1000
local wait_logged = false
local write_error_logged = false
local drift_logged = false
local stuck_logged_at = 0

local function log(message)
  DBH.Log("ContentRestored: " .. message)
end

if DBH.OnFrame and DBH.Game and DBH.Game.Vars then
  DBH.OnFrame(function()
    -- Save-path chapter: diagnostic only, it lags the live scene.
    local chapter = DBH.Game.GetChapterId and DBH.Game.GetChapterId() or nil
    if chapter == "" then
      chapter = nil
    end

    -- Live scene label written by the storyboard when it launches a scene.
    -- It can be nil before the first launch and briefly during a transition;
    -- only a long nil stretch counts as leaving the story.
    local scene = nil
    local scene_ok, scene_value = pcall(DBH.Game.Vars.GetString, SCENE_VAR, SCENE_OBJ)
    if scene_ok and type(scene_value) == "string" and scene_value ~= "" then
      scene = scene_value
    end
    if scene == nil then
      nil_frames = nil_frames + 1
      if nil_frames > NIL_DISARM_FRAMES then
        armed = false
        stable_value = nil
        last_scene = nil
      end
      return
    end
    nil_frames = 0

    if scene ~= last_scene then
      log("scene=" .. scene .. " (save-path chapter=" .. tostring(chapter) .. ")")
      if scene == CHAPTER_INTERRO then
        armed = true
        hank_helped = false
        police_frames = 0
        stable_value = nil
        wait_logged = false
        write_error_logged = false
        drift_logged = false
        stuck_logged_at = 0
        log("The Interrogation started; waiting for the Hank branch")
      elseif scene == CHAPTER_POLICE then
        police_frames = 0
        stable_value = nil
        wait_logged = false
        write_error_logged = false
        drift_logged = false
        stuck_logged_at = 0
        if armed then
          log("Police Works entered; confirming bHankHelpedInterrogation")
        end
      else
        -- Left the interrogation without reaching Police Works, or left Police
        -- Works. Forget the run so a later chapter-select load is not written.
        armed = false
        police_frames = 0
        stable_value = nil
      end
      last_scene = scene
    end

    if scene == CHAPTER_INTERRO then
      local ok, value = pcall(DBH.Game.Vars.GetString, SWITCH_VAR, SWITCH_OBJ)
      if ok and type(value) == "string" then
        if value == HANK_BRANCH then
          if not hank_helped then
            hank_helped = true
            log("Hank intervened (topJauge_Hanksave)")
          end
        elseif value == RESET_BRANCH and hank_helped then
          hank_helped = false
          log("conclusion restarted; Hank intervention cleared")
        end
      end
      return
    end

    if scene ~= CHAPTER_POLICE or not armed then
      return
    end

    police_frames = police_frames + 1

    local ok, current = pcall(DBH.Game.Vars.GetBool, FLAG, POLICE_OBJ)
    if not ok then
      if not wait_logged then
        wait_logged = true
        log("waiting for the Police Works variable container")
      end
      return
    end

    if current == hank_helped then
      if stable_value ~= hank_helped then
        stable_value = hank_helped
        log("bHankHelpedInterrogation = " .. tostring(hank_helped) ..
            " (readback=" .. tostring(current) .. ")")
      end
      return
    end

    if stable_value ~= nil and not drift_logged then
      drift_logged = true
      log("bHankHelpedInterrogation drifted to " .. tostring(current) ..
          "; rewriting " .. tostring(hank_helped))
    end

    -- Give the scene time to finish building its container. A nil readback
    -- means the variable is not there yet either, so keep waiting a little.
    if police_frames < WRITE_SETTLE_FRAMES then
      return
    end
    if current == nil and police_frames < WRITE_SETTLE_FRAMES * 2 then
      return
    end
    if police_frames - last_write_frame < WRITE_RETRY_FRAMES then
      return
    end

    last_write_frame = police_frames
    local wrote, written, why = pcall(DBH.Game.Vars.SetBool, FLAG, POLICE_OBJ, hank_helped)
    if (not wrote) or written == false then
      if not write_error_logged then
        write_error_logged = true
        log("could not write bHankHelpedInterrogation: " ..
            tostring((not wrote) and written or why))
      end
    end

    if stable_value == nil and police_frames >= WRITE_SETTLE_FRAMES * 2 and
       police_frames - stuck_logged_at >= 1800 then
      stuck_logged_at = police_frames
      log("bHankHelpedInterrogation still reads " .. tostring(current) ..
          " (want " .. tostring(hank_helped) .. "); still retrying")
    end
  end)
else
  log("DBH.OnFrame/DBH.Game.Vars missing; THANKS stays locked")
end
