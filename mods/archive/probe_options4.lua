-- probe_options4.lua - map the FPS enum, using log timestamps as the clock.
--
-- The mod sandbox has no os.clock, so we cannot time frames in Lua. Instead we
-- emit a timestamped marker every 30 frames; DBHook.log stamps each line to the
-- millisecond, so FPS per phase = 150 / (t_last - t_first), computed offline.
--
-- VSync is disabled for the measurement (else the refresh rate masks the cap)
-- and restored at the end, along with the original frame-rate setting. This
-- finally tells us whether enum 4 is "Unlimited" or just another cap.

local say = DBH.Log

local function rep(label, fn)
  local ok, v = pcall(fn)
  if ok then say("P4: " .. label .. " = " .. tostring(v) .. " [" .. type(v) .. "]"); return v end
  say("P4: " .. label .. " ERR " .. tostring(v)); return nil
end

local function qd(name)
  local c = QDScript and QDScript[name]
  if type(c) ~= "table" then return nil end
  return c[""]
end

local gm  = (type(QDR) == "table") and QDR.GameManager or nil
local G3D = qd("GS_3D_ENGINE")

local PHASES = { 0, 1, 2, 3, 4, "unlock" }
local PER_PHASE = 150   -- frames per measurement
local MARK = 30         -- frames between markers

local started, done = false, false
local boot = 0
local idx, pf, origLimit, origVSync = 0, 0, nil, nil

local function setPhase(p)
  if p == "unlock" then
    rep("UnlockFrameRate()", function() return gm:UnlockFrameRate() end)
  else
    rep("SetFrameRateLimit(" .. p .. ")", function() return CppCall(G3D, "SetFrameRateLimit", p) end)
  end
  pf = 0
  say("P4: phase=" .. tostring(p) .. " f=0")
end

DBH.OnFrame(function(frame)
  if done then return end
  boot = boot + 1
  if boot < 120 then return end

  if not started then
    started = true
    say("P4: === probe4 begin ===")
    origLimit = rep("orig GetFrameRateLimit()", function() return CppCall(G3D, "GetFrameRateLimit") end)
    origVSync = rep("orig GetVSync()", function() return CppCall(G3D, "GetVSync") end)
    rep("SetVSync(false)", function() return CppCall(G3D, "SetVSync", false) end)
    idx = 1
    setPhase(PHASES[idx])
    return
  end

  pf = pf + 1
  if pf % MARK == 0 then
    say("P4: phase=" .. tostring(PHASES[idx]) .. " f=" .. pf)
  end
  if pf >= PER_PHASE then
    say("P4: phase=" .. tostring(PHASES[idx]) .. " end")
    idx = idx + 1
    if idx > #PHASES then
      if origLimit ~= nil then
        rep("restore SetFrameRateLimit(" .. tostring(origLimit) .. ")", function()
          return CppCall(G3D, "SetFrameRateLimit", origLimit)
        end)
      end
      if origVSync ~= nil then
        rep("restore SetVSync(" .. tostring(origVSync) .. ")", function()
          return CppCall(G3D, "SetVSync", origVSync)
        end)
      end
      say("P4: === probe4 end ===")
      done = true
      return
    end
    setPhase(PHASES[idx])
  end
end)
