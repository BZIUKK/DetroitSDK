-- probe_options.lua - one-shot probe for the FPS-unlock + volume setters.
--
-- Track 1 of the options mod ships as a plain mods/*.lua (no script
-- substitution), so we first have to answer two questions the shipped script
-- and the census could not:
--
--   FPS   : what actually lifts the 30/60 cap?
--           candidates = GameManager:UnlockFrameRate(), or a sentinel passed to
--           GS_3D_ENGINE:SetFrameRateLimit().
--   AUDIO : what argument shape does GameManager:SetUserMusicVolume() want, and
--           what does its getter read back?
--
-- Every engine call is pcall-guarded. The probe restores the FPS cap and the
-- volume to their original values when it finishes, so the session is left
-- exactly as it was found. It runs once, ~3 s after boot (frame 180).

local say = DBH.Log

local function rep(label, fn)
  local ok, v = pcall(fn)
  if ok then
    say("PO: " .. label .. " = " .. tostring(v) .. " [" .. type(v) .. "]")
    return v
  end
  say("PO: " .. label .. " ERR " .. tostring(v))
  return nil
end

local function qd(name)
  local c = QDScript and QDScript[name]
  if type(c) ~= "table" then return nil end
  return c[""]
end

local gm  = (type(QDR) == "table") and QDR.GameManager or nil
local G3D = qd("GS_3D_ENGINE")

local done = false
local frames = 0

DBH.OnFrame(function()
  if done then return end
  frames = frames + 1
  if frames < 180 then return end
  done = true

  say("PO: === probe begin ===")
  say("PO: gm=" .. type(gm) .. "  G3D=" .. type(G3D) ..
      "  DBH=" .. tostring(DBH.version))

  -- ---- expose the exact method spellings once -------------------------------
  if type(gm) == "userdata" then
    local mt = getmetatable(gm)
    if type(mt) == "table" then
      local hits = {}
      for k in pairs(mt) do
        local s = tostring(k)
        if s:find("Volume") or s:find("FrameRate") or s:find("Frame") then
          hits[#hits + 1] = s
        end
      end
      table.sort(hits)
      say("PO: gm methods matching Volume/FrameRate (" .. #hits .. "):")
      for i = 1, #hits do say("PO:   " .. hits[i]) end
    end
  end

  -- ---- FPS ------------------------------------------------------------------
  say("PO: --- FPS ---")
  local orig = G3D and rep("G3D.GetFrameRateLimit()", function()
    return CppCall(G3D, "GetFrameRateLimit")
  end)

  -- route 1: GameManager unlock/lock
  if type(gm) == "userdata" then
    rep("gm:UnlockFrameRate()", function() return gm:UnlockFrameRate() end)
    rep("  G3D readback", function() return CppCall(G3D, "GetFrameRateLimit") end)
    rep("gm:LockFrameRate()", function() return gm:LockFrameRate() end)
    rep("  G3D readback", function() return CppCall(G3D, "GetFrameRateLimit") end)
  end

  -- route 2: sentinel sweep on SetFrameRateLimit
  for _, v in ipairs({ 0, -1, 2, 3, 120, 999 }) do
    rep("SetFrameRateLimit(" .. v .. ")", function()
      return CppCall(G3D, "SetFrameRateLimit", v)
    end)
    rep("  readback", function() return CppCall(G3D, "GetFrameRateLimit") end)
  end
  if orig ~= nil then
    rep("restore SetFrameRateLimit(" .. tostring(orig) .. ")", function()
      return CppCall(G3D, "SetFrameRateLimit", orig)
    end)
  end

  -- ---- AUDIO ----------------------------------------------------------------
  say("PO: --- AUDIO ---")
  if type(gm) ~= "userdata" then
    say("PO: no gm, audio probe skipped")
    say("PO: === probe end ===")
    return
  end

  local function readVols(tag)
    say("PO: vols[" .. tag .. "] master=" .. tostring(gm:GetUserMasterVolume()) ..
        " music=" .. tostring(gm:GetUserMusicVolume()) ..
        " sound=" .. tostring(gm:GetUserSoundVolume()) ..
        " voice=" .. tostring(gm:GetUserVoiceVolume()))
  end

  local origMusic = rep("GetUserMusicVolume()", function() return gm:GetUserMusicVolume() end)
  readVols("live")

  -- route 1: direct userdata setter
  for _, v in ipairs({ 0, 0.5, 1 }) do
    rep("gm:SetUserMusicVolume(" .. v .. ")", function() return gm:SetUserMusicVolume(v) end)
    rep("  readback", function() return gm:GetUserMusicVolume() end)
  end
  -- route 2: the CppCall bridge form the shipped script uses
  rep("CppCall(gm,'SetUserMusicVolume',0.5)", function()
    return CppCall(gm, "SetUserMusicVolume", 0.5)
  end)
  rep("  readback", function() return gm:GetUserMusicVolume() end)

  -- route 3: the exact shipped pattern, if the GO_ object is visible to a mod
  local go = QDScript and QDScript.GO_b31ecf7d661f93b0
  say("PO: QDScript.GO_b31ecf7d661f93b0 = " .. type(go))
  if type(go) == "table" and go[""] ~= nil then
    local ci = rep("GetCI()", function() return CppCall(go[""], "GetCI") end)
    if ci ~= nil then
      rep("ci:SetUserMusicVolume(0.5)", function() return ci:SetUserMusicVolume(0.5) end)
      rep("  readback", function() return gm:GetUserMusicVolume() end)
    end
  end

  if origMusic ~= nil then
    rep("restore SetUserMusicVolume(" .. tostring(origMusic) .. ")", function()
      return gm:SetUserMusicVolume(origMusic)
    end)
  end
  readVols("restored")
  say("PO: === probe end ===")
end)
