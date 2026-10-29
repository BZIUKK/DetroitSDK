-- unlock_fps.lua - lift the PC frame-rate cap (the missing "OFF").
--
-- Detroit's PC video options only offer two frame-rate choices (30 / 60), but the
-- engine's cap setting is an enum of five. Measured live with VSync forced off
-- (mods/archive/probe_options4.lua, 150-frame windows; FPS derived from DBHook.log
-- timestamps because the mod sandbox has no os.clock):
--
--     SetFrameRateLimit(0) ->  29.8 fps   (30)
--     SetFrameRateLimit(1) ->  59.2 fps   (60)
--     SetFrameRateLimit(2) ->  85.3 fps   (90)
--     SetFrameRateLimit(3) -> 134.0 fps   (144)
--     SetFrameRateLimit(4) -> 496.7 fps   (Unlimited)
--     GameManager:UnlockFrameRate() -> 487.0 fps
--
-- IMPLEMENTATION NOTE (learned the hard way): do NOT call UnlockFrameRate() on a
-- timer. The pause menu drives the *same* frame-rate lock (GameManager also has
-- PauseGame/ResumeGame/SetPauseMode/SwitchPauseGame); a periodic UnlockFrameRate()
-- acts as a spurious "resume" -> the game un-pauses by itself while you sit in the
-- menu (and the pause music duck gets stuck). So this mod instead writes the cap
-- *setting* (index 4 = Unlimited) once and only re-applies it if the setting has
-- reverted. It never touches the runtime lock, so pause/resume behaves normally.
--
-- NOTE: with VSync on (the default) a 60 Hz display still caps you at 60; the
-- increase is only visible with VSync off (options menu) or a >60 Hz panel.
-- Observed: the game boots at setting 0 (its own saved option), the mod raises the
-- *runtime* cap to 4, and GraphicOptions.JSON is the game's own file (it kept
-- FRAME_RATE_LIMIT 0), so the mod re-applies on every launch. Per-session, not a
-- saved option.

local say = DBH.Log

local TARGET_INDEX  = 4    -- 4 = Unlimited (see the enum above)
local APPLY_AT_FRAME = 120 -- let the engine settle after boot
local CHECK_EVERY   = 600  -- frames between setting checks (silent unless it reverted)
local HEARTBEAT     = 1200 -- frames between status lines (also the FPS clock)

local function engine()
  local c = QDScript and QDScript.GS_3D_ENGINE
  return (type(c) == "table") and c[""] or nil
end

local function call(e, m, ...)
  if e == nil then return false, "no 3D engine" end
  return pcall(CppCall, e, m, ...)
end

local function check(e)
  local ok, v = call(e, "GetFrameRateLimit")
  return ok and tonumber(v) or nil
end

local installed, frames = false, 0

DBH.OnFrame(function(frame)
  frames = frames + 1
  local e = engine()

  if not installed then
    if frames < APPLY_AT_FRAME then return end
    installed = true

    local _, before = call(e, "GetFrameRateLimit")
    say("UF: before GetFrameRateLimit() = " .. tostring(before))
    local ok, v = call(e, "SetFrameRateLimit", TARGET_INDEX)
    say("UF: SetFrameRateLimit(" .. TARGET_INDEX .. ") = " ..
        (ok and tostring(v) or ("ERR " .. tostring(v))))
    say("UF: cap setting now = " .. tostring(check(e)) .. " (no runtime-lock calls: pause stays intact)")
    return
  end

  if frames % CHECK_EVERY == 0 then
    local cur = check(e)
    if cur ~= nil and cur ~= TARGET_INDEX then
      -- the engine (or the options menu) reverted the cap: put it back.
      local ok, v = call(e, "SetFrameRateLimit", TARGET_INDEX)
      say("UF: cap reverted to " .. tostring(cur) .. "; re-applied -> " ..
          (ok and tostring(check(e)) or ("ERR " .. tostring(v))))
    end
  end

  if frames % HEARTBEAT == 0 then
    local _, vs = call(e, "GetVSync")
    say("UF: heartbeat frame=" .. frame ..
        " limit=" .. tostring(check(e)) .. " vsync=" .. tostring(vs))
  end
end)
