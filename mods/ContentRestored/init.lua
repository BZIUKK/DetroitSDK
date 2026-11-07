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

-- Optional script restoration shipped alongside this mod. Register it only
-- when the compiled chunk is present, so a missing file does not log a load
-- failure at the target script's load time.
if DBH.File.Exists("ContentRestored/fConclusion1.luac") then
  DBH.Scripts.Replace("fConclusion1", "ContentRestored/fConclusion1.luac")
end
