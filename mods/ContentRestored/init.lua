-- ContentRestored: unlock the Police Works "Waiting For Hank" THANKS choice.
--
-- The THANKS choice record carries three condition slots. The game gates the
-- DESK option with slot A, and the shipped THANKS record leaves slot A empty
-- (no availability condition) while putting `(bHankHelpedInterrogation) ==
-- (false)` in slot C. The observable result is that THANKS is offered
-- unconditionally, whatever the flag says.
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
-- game uses for Hank's intervention, then write the flag on the first frame of
-- Police Works, where the variable is known.
--
-- Writing every Police Works entry (true or false) also makes replays
-- deterministic: an interrogation run without the intervention clears a stale
-- `true` from an earlier run in the same save. Loading Police Works directly
-- (chapter select, no interrogation seen this session) is left untouched.
local CHAPTER_INTERRO = "0401C The Interrogation"
local CHAPTER_POLICE = "0301C Police Works"

local SWITCH_VAR = "b75dfad0-7e30-45d7-8601-73294d43731c" -- conclusion branch string
local SWITCH_OBJ = "GO_2e6ee68a2ba03afa"                  -- ZInterrogationDoor object
local HANK_BRANCH = "topJauge_Hanksave"                   -- Hank intervenes for Connor

local FLAG = "5585cafa-d839-433c-b476-decbae0b0b6f"       -- bHankHelpedInterrogation
local POLICE_OBJ = "GO_d219b70d2142240"                   -- Police Works variable holder

local interro_seen = false
local hank_helped = false
local police_done = false
local write_warned = false

if DBH.OnFrame and DBH.Game and DBH.Game.Vars then
  DBH.OnFrame(function()
    local chapter = DBH.Game.GetChapterId and DBH.Game.GetChapterId() or nil

    if chapter == CHAPTER_INTERRO then
      if not interro_seen then
        interro_seen = true
        hank_helped = false
        police_done = false
        write_warned = false
        DBH.Log("ContentRestored: The Interrogation started; waiting for the Hank branch")
      end
      local ok, value = pcall(DBH.Game.Vars.GetString, SWITCH_VAR, SWITCH_OBJ)
      if ok and value == HANK_BRANCH and not hank_helped then
        hank_helped = true
        DBH.Log("ContentRestored: Hank intervened (topJauge_Hanksave)")
      end
      return
    end

    if chapter ~= CHAPTER_POLICE or not interro_seen or police_done then
      return
    end

    local ok, written, why = pcall(DBH.Game.Vars.SetBool, FLAG, POLICE_OBJ, hank_helped)
    if ok and written ~= false then
      police_done = true
      DBH.Log("ContentRestored: bHankHelpedInterrogation = " .. tostring(hank_helped))
    elseif not write_warned then
      write_warned = true
      DBH.Log("ContentRestored: could not write bHankHelpedInterrogation: " ..
              tostring(why or written))
    end
  end)
else
  DBH.Log("ContentRestored: DBH.OnFrame/DBH.Game.Vars missing; THANKS stays locked")
end
