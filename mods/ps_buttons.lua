-- ps_buttons.lua - show PlayStation button glyphs on a PC gamepad.
--
-- The PC UI already ships both glyph sets. It does not choose them from the
-- platform or from a UI asset table: QD_UI_DATA.getController() reads the
-- owner-less global `iControllerType`, and GLOBAL_ACTION_01 uses the Xbox
-- assets only when that value is exactly XBOX (1):
--
--     ControlsTypes.PS4      = 0   <- the PlayStation branch
--     ControlsTypes.XBOX     = 1
--     ControlsTypes.KEYBOARD = 2
--     ControlsTypes.MOUSE    = 3
--
-- So the whole mod is one global write. It deliberately does NOT patch
-- UI_MENU_RESOURCE, install a UI hook, or replace glyph assets.
--
-- Default policy: only rewrite XBOX (1) to PS4 (0). Keyboard/mouse prompts are
-- left alone. The engine rewrites iControllerType back to XBOX while a pad is
-- active, so the write is re-applied on the next check. Set
-- OVERRIDE_KEYBOARD = true to force PS4 glyphs for every device.
--
-- Existing prompts may keep the old glyph until their text is re-set; the next
-- prompt uses the new set. `mods/archive/ps_buttons_probe.lua` is the one-shot
-- diagnostic version that writes once and logs whether the engine overwrites it.

local say = DBH.Log

local TARGET            = 0     -- ControlsTypes.PS4
local XBOX              = 1     -- ControlsTypes.XBOX
local OVERRIDE_KEYBOARD = false -- true: force PS4 glyphs for keyboard/mouse too
local APPLY_AT_FRAME    = 120   -- let the engine create its global store
local CHECK_EVERY       = 15    -- ~0.25 s at 60 fps; the engine rewrites the global
local LOG_CHANGES       = true

local function global_store()
  local cls = QDScript and QDScript.GS_GLOBAL_VARIABLES
  return cls and cls[""] or nil
end

local function get_type()
  local ok, v = pcall(DBH.GlobalVariable, "iControllerType")
  if ok and v ~= nil then return tonumber(v) end
  return nil
end

local function set_type(v)
  -- 0.10.0 adds DBH.SetGlobalVariable; the raw call keeps this mod usable on
  -- 0.9.x while the new DLL is being tested.
  if type(DBH.SetGlobalVariable) == "function" then
    return DBH.SetGlobalVariable("iControllerType", v)
  end
  local svc = global_store()
  if not svc then return false, "no GS_GLOBAL_VARIABLES" end
  local ok, e = pcall(CppCall, svc, "SetVariableInt", "iControllerType", v)
  if ok then return true, "SetVariableInt" end
  return false, tostring(e)
end

local function label(v)
  if v == nil then return "nil" end
  if v == 0 then return "PS4" end
  if v == 1 then return "XBOX" end
  if v == 2 then return "KEYBOARD" end
  if v == 3 then return "MOUSE" end
  return tostring(v)
end

local frames = 0
local last = nil
local last_error = nil

if type(DBH.SetGlobalVariable) == "function" then
  say("PSB: using DBH.SetGlobalVariable (DBH " .. tostring(DBH.version) .. ")")
else
  say("PSB: using raw CppCall fallback")
end

local function log_change(v)
  if not LOG_CHANGES or v == last then return end
  say("PSB: iControllerType " .. label(last) .. " -> " .. label(v))
  last = v
end

local function apply(v)
  local ok, m = set_type(TARGET)
  local after = get_type()
  if ok then
    say("PSB: " .. label(v) .. " -> " .. label(TARGET) ..
        " (" .. tostring(m) .. "), readback=" .. label(after))
    last = TARGET
    last_error = nil
  else
    local text = tostring(m)
    if text ~= last_error then
      last_error = text
      say("PSB: write failed: " .. text)
    end
  end
end

DBH.OnFrame(function(frame)
  frames = frames + 1
  if frames < APPLY_AT_FRAME or frames % CHECK_EVERY ~= 0 then return end

  local v = get_type()
  log_change(v)
  if v == nil then return end

  if v == XBOX or (OVERRIDE_KEYBOARD and v ~= TARGET) then
    apply(v)
  end
end)
