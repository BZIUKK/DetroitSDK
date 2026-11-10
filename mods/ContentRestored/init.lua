-- ContentRestored: unlock the Police Works "Waiting For Hank" THANKS choice.
--
-- The shipped THANKS condition points at a dead condition id; this rule swaps
-- it for the bank's own `(bHankHelpedInterrogation) == (true)` expression while
-- the SEQUENCE entry streams in memory. Nothing on disk is modified.
--
-- The offset form is required: the parser reads the condition ids 4 bytes at a
-- time, so a contiguous 17-byte pattern rule can never match. See
-- docs/sequence-patch.md for the entry layout and the verification rules.
--
-- This file is the entry point of a folder mod: every .lua under
-- mods\ContentRestored runs under the same mod name ("ContentRestored"), and
-- unloading/renaming the folder releases the rules below.

local ENTRY_SIZE = 177086       -- fileID 10168, uncompressed entry size
local ID_OFFSET = 0x54C5        -- 8-byte condition id in the THANKS record

local DEAD_ID = "9b02d3a93db84d84"
local LIVE_ID = "a5b49b6ccb325e4a"  -- (bHankHelpedInterrogation) == (true)

if DBH.Sequence.Patch(ENTRY_SIZE, ID_OFFSET, DEAD_ID, LIVE_ID) then
  DBH.Log("ContentRestored: SEQUENCE 10168 THANKS condition enabled")
else
  DBH.Log("ContentRestored: could not register the SEQUENCE rule")
end

-- The game never writes bHankHelpedInterrogation during normal play (only the
-- "CrossScene 01" debug cheat does), so the condition above would never become
-- true. The replacement chunk for The Interrogation's ZInterrogationDoor writes
-- it where the game records the intervention: the `topJauge_Hanksave` branch.
-- It also clears the flag at the conclusion decision, so each interrogation run
-- is independent of earlier runs in the same save.
--
-- The chunk is compiled from out\police\interro\ZInterrogationDoor.lua with the
-- float-number Lua 5.1 build (build\luac-float\luac.exe). Its switch tables use
-- the `local case = t[expr] or t.Default` shape that tools/qdlua/lua51_decomp.py
-- used to lose; that decompiler bug is fixed, and the chunk was re-verified by
-- decompiling it again after compilation.
if DBH.File.Exists("ContentRestored/ZInterrogationDoor.luac") then
  DBH.Scripts.Replace("ZInterrogationDoor", "ContentRestored/ZInterrogationDoor.luac")
  DBH.Log("ContentRestored: ZInterrogationDoor replacement registered")
else
  DBH.Log("ContentRestored: ZInterrogationDoor.luac missing; the THANKS choice stays locked")
end
