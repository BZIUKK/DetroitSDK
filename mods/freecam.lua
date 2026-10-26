-- mods/freecam.lua - manual free-cam toggle through DBH.Game.Camera.
--
-- Press C to toggle. The API resolves the 4003 viewport and the 4204 camera
-- director separately; SetFreeCam is refused until IsReady() is true, because
-- ViewportMakeFreeCam/ViewportDisableFreeCam do not null-check a missing
-- viewport (they fault at exe+0x84130d / exe+0x520). There is no timer and no
-- automatic disable: this mod owns the toggle policy.

if not DBH or not DBH.Log or not DBH.Game or not DBH.Game.Camera then return end
if not DBH.Input or not DBH.Input.WasPressed then return end

local TAG = 'FREECAM'
local cam = DBH.Game.Camera
local n = 0
local last_ready = nil

DBH.Game.OnEvent(function(ev)
  if ev.type == 'scene_start' or ev.type == 'scene_end' or ev.type == 'checkpoint' then
    DBH.Log(TAG .. ' event=' .. tostring(ev.type) ..
      ' ready=' .. tostring(cam.IsReady()) ..
      ' freecam=' .. tostring(cam.IsFreeCam()))
  end
end)

DBH.OnFrame(function(f)
  n = n + 1
  if n % 60 == 0 then
    local ready = cam.IsReady()
    if ready ~= last_ready then
      last_ready = ready
      DBH.Log(TAG .. ' camera ready=' .. tostring(ready) ..
        ' freecam=' .. tostring(cam.IsFreeCam()))
    end
  end

  if not DBH.Input.WasPressed('C') then return end

  local want = not cam.IsFreeCam()
  DBH.Log(TAG .. ' toggle f=' .. tostring(f) .. ' -> ' .. tostring(want) ..
    ' ready=' .. tostring(cam.IsReady()))
  if DBH.LogFlush then DBH.LogFlush() end

  local ok, err = cam.SetFreeCam(want)
  if ok then
    DBH.Log(TAG .. ' SetFreeCam(' .. tostring(want) .. ') ok')
  else
    DBH.Log(TAG .. ' SetFreeCam(' .. tostring(want) .. ') failed: ' .. tostring(err))
  end
end)

DBH.Log(TAG .. ' loaded; press C to toggle freecam')
