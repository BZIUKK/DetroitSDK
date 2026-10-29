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
-- active, so the write is re-applied on the next poll.
--
-- Polling is wall-clock, not frame-based: the game ships an uncapped-FPS mod,
-- and `frame % 15` means a different interval at every frame rate.
--
-- Uses hardcoded defaults (see the cfg table in the source).

local say = DBH.Log

local cfg = {
  target = 0,              -- 0 PS4, 1 XBOX, 2 KEYBOARD, 3 MOUSE
  override_keyboard = false, -- true: force the target glyphs for every device
  apply_after_ms = 2000,   -- let the engine create its global store first
  check_every_ms = 250,    -- the engine rewrites the global while a pad is active
  log_changes = true,
}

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

-- Millisecond clock with a fallback: an older DLL has no GetTimeMs, in which
-- case accumulate measured frame times instead of counting frames.
local acc_ms = 0
local function now_ms()
  local f = DBH.Perf and DBH.Perf.GetTimeMs
  if f then
    local v = f()
    if type(v) == "number" then return v end
  end
  local frame = DBH.Perf and DBH.Perf.GetFrameTimeMs and DBH.Perf.GetFrameTimeMs()
  if type(frame) ~= "number" or frame <= 0 then frame = 1000 / 60 end
  acc_ms = acc_ms + frame
  return acc_ms
end

local started_at = nil
local last_check = nil
local last = nil
local last_error = nil

if type(DBH.SetGlobalVariable) == "function" then
  say("PSB: using DBH.SetGlobalVariable (DBH " .. tostring(DBH.version) .. ")")
else
  say("PSB: using raw CppCall fallback")
end

local function log_change(v)
  if not cfg.log_changes or v == last then return end
  say("PSB: iControllerType " .. label(last) .. " -> " .. label(v))
  last = v
end

local function apply(v)
  local ok, m = set_type(cfg.target)
  local after = get_type()
  if ok then
    say("PSB: " .. label(v) .. " -> " .. label(cfg.target) ..
        " (" .. tostring(m) .. "), readback=" .. label(after))
    last = cfg.target
    last_error = nil
  else
    local text = tostring(m)
    if text ~= last_error then
      last_error = text
      say("PSB: write failed: " .. text)
    end
  end
end

DBH.OnUnload(function()
  -- Nothing is patched; the engine owns the value.
  say("PSB: unloaded")
end)

DBH.OnFrame(function()
  local now = now_ms()
  if started_at == nil then started_at = now end
  if now - started_at < cfg.apply_after_ms then return end
  if last_check ~= nil and now - last_check < cfg.check_every_ms then return end
  last_check = now

  local v = get_type()
  log_change(v)
  if v == nil then return end

  if v == 1 or (cfg.override_keyboard and v ~= cfg.target) then
    apply(v)
  end
end)

say("PSB: loaded")
