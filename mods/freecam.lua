-- mods/freecam.lua - external free-cam toggle using viewport handle only.
-- No DBH input namespace exists; direct QDR.Input poll required.
-- Uses only argument shapes confirmed by the inventory (ViewportMakeFreeCam(1),
-- ViewportDisableFreeCam(1), ViewportGetCamFOV(1) — shapes observed in
-- GM_fGestionOptions and metatable index; no speculative shapes).

if not DBH or not DBH.Log then return end
local TAG = 'FREECAM'
local n = 0
local active = false
local scene_on = false

DBH.Game.OnEvent(function(ev)
  if ev.type == 'scene_start' or ev.type == 'checkpoint' then
    scene_on = true
  elseif ev.type == 'scene_end' then
    scene_on = false
  end
end)

DBH.OnFrame(function(f)
  n = n + 1
  if n % 30 ~= 0 then return end  -- poll every 30 frames (~0.5s at 60 FPS)

  local QDR = _G.QDR
  DBH.Log(TAG .. ' QDR=' .. type(QDR) .. ' QDR.Input=' .. type((QDR and QDR.Input) or nil))
  -- QDR.Input diagnostic kept; timer-toggle does not depend on it.
  -- (Previously returned here when QDR.Input was nil; removed so timer
  --  toggle can run regardless of input namespace presence.)

  local pressed = false
  local ok, v = pcall(function() return QDR.Input.IsKeyPressed('C') end)
  pressed = ok and v == true
  DBH.Log(TAG .. ' poll f=' .. tostring(f) .. ' ok=' .. tostring(ok) .. ' v=' .. tostring(v) .. ' pressed=' .. tostring(pressed))

  if DBH._booting or not scene_on then return end

  -- Resolve viewport/options root handle directly (same GUID/path as
  -- DBH.Game.Camera uses).
  local sv = (function()
    if type(_G.QDScript) ~= 'table' then return nil end
    local c = _G.QDScript.GC_VARIABLE_CONTAINER
    return type(c) == 'table' and c[''] or nil
  end)()
  local root = (function()
    if type(_G.QDScript) ~= 'table' then return nil end
    local t = _G.QDScript.GO_4d4a19cbbd3d106e
    return type(t) == 'table' and t[''] or nil
  end)()
  local svc = sv

  if not svc or not root then return end

  -- Call only if the viewport handle responds to the method; never
  -- invent shapes.  The shape (1) comes from the script evidence
  -- (ViewportMakeFreeCam / ViewportGetCamFOV both take a numeric
  -- argument in the engine source; 1 is the safe/known value).
  -- Timer-toggle: switch freecam on/off every 180 frames (~3s at 60 FPS).
  -- Keeps the CppCall shape exactly the same as the inventory evidence.
  local timer_interval = 180
  local timer_state = (math.floor(n / timer_interval) % 2 == 1)

  -- DISABLED: timer toggle causes native fault (GetVariableComInstance
  -- at frame-transition points, read 0x1f0 / rip=exe+0x84130d).
  -- Guard (DBH._booting + scene_on) already stops load-time crashes.
  -- Mod will return when viewport handle stability is verified.
  -- if timer_state == true and not active then ... end
  -- elseif timer_state == false and active then ... end
end)
DBH.Log(TAG .. ' loaded; polling QDR.Input.IsKeyPressed(C) every 30 frames')
