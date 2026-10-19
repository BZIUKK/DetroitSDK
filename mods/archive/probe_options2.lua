-- probe_options2.lua - second, decisive probe for the FPS + audio work.
--
-- Round 1 established:
--   * gm:UnlockFrameRate() exists; gm:LockFrameRate() wants a NUMBER.
--   * G3D:SetFrameRateLimit() round-trips 0..3, clamps 120/999 -> 0.
--   * gm:SetUserMusicVolume(0/0.5/1) always reads back 0.
--
-- Round 2 asks:
--   * FPS  : which SetFrameRateLimit values are valid (0..8, 16..144)? what does
--            LockFrameRate(n) do? does the exotic enum value survive?
--   * AUDIO: do NEGATIVE (dB) music volumes stick? is the API simply inert?
--   * SURFACE: dump the FrameRate/Fps/Time methods on GS_3D_ENGINE and the
--            Volume/RTPC/Sound methods on COM_SOUND_MANAGER, so we stop guessing.
--
-- Restores the FPS cap (orig) and music volume (orig) at the end.

local say = DBH.Log

local function rep(label, fn)
  local ok, v = pcall(fn)
  if ok then
    say("P2: " .. label .. " = " .. tostring(v) .. " [" .. type(v) .. "]")
    return v
  end
  say("P2: " .. label .. " ERR " .. tostring(v))
  return nil
end

local function qd(name)
  local c = QDScript and QDScript[name]
  if type(c) ~= "table" then return nil end
  return c[""]
end

local function methods(u, filter)
  local mt = type(u) == "userdata" and getmetatable(u) or nil
  if type(mt) ~= "table" then return {} end
  local hits = {}
  for k in pairs(mt) do
    local s = tostring(k)
    if not filter or s:find(filter) then hits[#hits + 1] = s end
  end
  table.sort(hits)
  return hits
end

local gm   = (type(QDR) == "table") and QDR.GameManager or nil
local G3D  = qd("GS_3D_ENGINE")
local SND  = (type(QDT) == "table") and QDT.COM_SOUND_MANAGER or nil

local done, frames = false, 0

DBH.OnFrame(function()
  if done then return end
  frames = frames + 1
  if frames < 180 then return end
  done = true

  say("P2: === probe2 begin ===")

  -- ---- method surface dumps ------------------------------------------------
  local g3dm = methods(G3D, "Frame")
  for _, m in ipairs(methods(G3D, "Fps")) do g3dm[#g3dm + 1] = m end
  for _, m in ipairs(methods(G3D, "Time")) do g3dm[#g3dm + 1] = m end
  table.sort(g3dm)
  say("P2: GS_3D_ENGINE Frame/Fps/Time methods (" .. #g3dm .. "):")
  for i = 1, #g3dm do say("P2:   " .. g3dm[i]) end

  say("P2: COM_SOUND_MANAGER type=" .. type(SND))
  local sndm = {}
  for _, f in ipairs({ "Volume", "RTPC", "Rtpc", "Sound" }) do
    for _, m in ipairs(methods(SND, f)) do sndm[#sndm + 1] = m end
  end
  table.sort(sndm)
  say("P2: COM_SOUND_MANAGER Volume/RTPC/Sound methods (" .. #sndm .. "):")
  for i = 1, #sndm do say("P2:   " .. sndm[i]) end

  -- ---- FPS ------------------------------------------------------------------
  say("P2: --- FPS ---")
  local orig = rep("G3D.GetFrameRateLimit()", function()
    return CppCall(G3D, "GetFrameRateLimit")
  end)
  for _, v in ipairs({ 1, 2, 3, 4, 5, 6, 7, 8, 16, 32, 64, 144 }) do
    rep("SetFrameRateLimit(" .. v .. ")", function()
      return CppCall(G3D, "SetFrameRateLimit", v)
    end)
    rep("  readback", function() return CppCall(G3D, "GetFrameRateLimit") end)
  end
  for _, v in ipairs({ 0, 1, 2, 3, 30, 60, 120, 144, -1 }) do
    rep("LockFrameRate(" .. v .. ")", function() return gm:LockFrameRate(v) end)
    rep("  readback", function() return CppCall(G3D, "GetFrameRateLimit") end)
  end
  rep("UnlockFrameRate()", function() return gm:UnlockFrameRate() end)
  rep("  readback", function() return CppCall(G3D, "GetFrameRateLimit") end)
  if orig ~= nil then
    rep("restore SetFrameRateLimit(" .. tostring(orig) .. ")", function()
      return CppCall(G3D, "SetFrameRateLimit", orig)
    end)
  end

  -- ---- AUDIO ----------------------------------------------------------------
  say("P2: --- AUDIO ---")
  local origM = rep("GetUserMusicVolume()", function() return gm:GetUserMusicVolume() end)
  for _, v in ipairs({ 0, -1, -3, -6, -12, -20, -40, -80, 1, 2, 5, 10, 50, 100 }) do
    rep("SetUserMusicVolume(" .. v .. ")", function() return gm:SetUserMusicVolume(v) end)
    rep("  readback", function() return gm:GetUserMusicVolume() end)
  end
  if origM ~= nil then
    rep("restore SetUserMusicVolume(" .. tostring(origM) .. ")", function()
      return gm:SetUserMusicVolume(origM)
    end)
  end

  say("P2: === probe2 end ===")
end)
