-- bus_sweep.lua - hold each CustomizeBusMixing bus at 0 for ~4s, then restore 100.
-- The user listens for the bus that silences music (and notes the ID in the overlay).
local FIRST_FRAME = 3000
local MUTE_FRAMES = 240
local RESTORE_FRAMES = 120
local GAP_FRAMES = 30
local FIRST_BUS = 0
local LAST_BUS = 63

local bus = FIRST_BUS
local phase = "idle"
local phase_frame = 0
local finished = false

local function setbus(S, id, vol)
  local ok, res = pcall(function() return S.CustomizeBusMixing(id, vol, 0) end)
  return ok, res
end

DBH.OnFrame(function(frame)
  if finished or frame < FIRST_FRAME then return end
  local S = (type(QDT) == "table") and QDT.COM_SOUND_MANAGER or nil
  if S == nil then return end

  if phase == "idle" then
    if bus > LAST_BUS then
      finished = true
      DBH.Log("BUSSWEEP: done")
      return
    end
    local ok, res = setbus(S, bus, 0)
    DBH.Log("BUSSWEEP: id=" .. bus .. " MUTE ok=" .. tostring(ok) .. " res=" .. tostring(res))
    phase = "mute"
    phase_frame = frame
  elseif phase == "mute" and frame - phase_frame >= MUTE_FRAMES then
    local ok, res = setbus(S, bus, 100)
    DBH.Log("BUSSWEEP: id=" .. bus .. " RESTORE ok=" .. tostring(ok) .. " res=" .. tostring(res))
    phase = "restore"
    phase_frame = frame
  elseif phase == "restore" and frame - phase_frame >= RESTORE_FRAMES then
    phase = "gap"
    phase_frame = frame
  elseif phase == "gap" and frame - phase_frame >= GAP_FRAMES then
    bus = bus + 1
    phase = "idle"
  end
end)
