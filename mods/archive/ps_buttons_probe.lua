-- ps_buttons_probe.lua - one-shot diagnostic for the PS button glyph switch.
--
-- Not loaded by default (the loader globs mods\*.lua, not mods\archive\).
-- Copy it to mods\ and disable ps_buttons.lua first if you want a clean run.
--
-- What it proves:
--   1. the live iControllerType value before the write;
--   2. whether GS_GLOBAL_VARIABLES.SetVariableInt accepts PS4 (0);
--   3. whether the engine leaves that value alone, or rewrites it on the next
--      input/device change (the only open question for the final mod).
--
-- It writes exactly once, so a later value is an engine rewrite, not this mod.

local say = DBH.Log

local WRITE_AT_FRAME = 180
local CHECK_EVERY    = 60

local function global_store()
  local cls = QDScript and QDScript.GS_GLOBAL_VARIABLES
  return cls and cls[""] or nil
end

local GET_GLOBAL_INT = (DBH.Game and DBH.Game.GetGlobalInt) or DBH.GlobalVariable
local SET_GLOBAL = (DBH.Game and DBH.Game.SetGlobal) or DBH.SetGlobalVariable

local function get_type()
  if type(GET_GLOBAL_INT) ~= "function" then return nil end
  local ok, v = pcall(GET_GLOBAL_INT, "iControllerType")
  if ok and v ~= nil then return tonumber(v) end
  return nil
end

local function set_type(v)
  if type(SET_GLOBAL) == "function" then
    return SET_GLOBAL("iControllerType", v)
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

local function mainpad()
  local gm = QDR and QDR.GameManager
  if gm == nil then return "nil" end
  local ok, v = pcall(function() return gm:GetMainPad() end)
  if not ok then return "ERR " .. tostring(v) end
  return tostring(v) .. " [" .. type(v) .. "]"
end

local function inverted()
  local get_bool = DBH.Game and DBH.Game.GetGlobalBool
  if type(get_bool) == "function" then
    local ok, v = pcall(get_bool, "bIsCircleAndCrossInverted")
    if ok and v ~= nil then return tostring(v) .. " (global)" end
  end
  local get_owner = (DBH.Dev and DBH.Dev.GetVariable) or DBH.GetVariable
  local ok, v = pcall(get_owner, "bIsCircleAndCrossInverted")
  if ok and v ~= nil then return tostring(v) .. " (owner)" end
  return "unresolved"
end

local frames = 0
local wrote = false
local last = nil
local last_pad = nil

local function log_state(tag)
  local v = get_type()
  local pad = mainpad()
  if v ~= last then
    say("PSBP: " .. tag .. " frame=" .. frames .. " iControllerType " ..
        label(last) .. " -> " .. label(v) ..
        " pad=" .. pad .. " inverted=" .. inverted())
    last = v
  elseif pad ~= last_pad then
    say("PSBP: " .. tag .. " frame=" .. frames .. " pad " ..
        tostring(last_pad) .. " -> " .. pad .. " iControllerType=" .. label(v))
  end
  last_pad = pad
  return v
end

DBH.OnFrame(function(frame)
  frames = frames + 1
  if frames % CHECK_EVERY ~= 0 then return end

  local v = log_state("watch")
  if v == nil or wrote or frames < WRITE_AT_FRAME then return end

  wrote = true
  say("PSBP: === write begin === frame=" .. frames ..
      " before=" .. label(v) .. " pad=" .. mainpad() ..
      " inverted=" .. inverted())
  local ok, m = set_type(0)
  local after = get_type()
  say("PSBP: SetVariableInt('iControllerType',0) ok=" .. tostring(ok) ..
      " method=" .. tostring(m) .. " after=" .. label(after))
  say("PSBP: === write end (now observing for engine rewrites) ===")
end)
