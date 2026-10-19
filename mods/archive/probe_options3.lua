-- probe_options3.lua - measure the FPS enum + dump the sound API.
--
-- Round 2 showed G3D:SetFrameRateLimit() round-trips 0..4 (5+ clamps to 0) and
-- that Get/Lock/UnlockFrameRate do not move the *setting* read-back. If the
-- enum is {30,60,90,144,Unlimited} (as the UI resource's label block suggests),
-- index 4 is the "OFF" we want -- but we must prove it actually uncaps.
--
-- So this probe briefly disables VSync (else the refresh rate masks the cap),
-- measures real FPS at each setting with os.clock(), then calls UnlockFrameRate()
-- and measures again. VSync and the frame-rate setting are restored at the end.

local say = DBH.Log

local function rep(label, fn)
  local ok, v = pcall(fn)
  if ok then say("P3: " .. label .. " = " .. tostring(v) .. " [" .. type(v) .. "]"); return v end
  say("P3: " .. label .. " ERR " .. tostring(v)); return nil
end

local function qd(name)
  local c = QDScript and QDScript[name]
  if type(c) ~= "table" then return nil end
  return c[""]
end

local gm  = (type(QDR) == "table") and QDR.GameManager or nil
local G3D = qd("GS_3D_ENGINE")
local clock = (type(os) == "table" and type(os.clock) == "function") and os.clock or nil

local PHASES = { 0, 1, 2, 3, 4, "unlock" }
local WINDOW = 2.0  -- seconds per measurement

local started, idx, t0, count, origLimit, origVSync = false, 0, 0, 0, nil, nil
local done = false
local frames = 0

local function setPhase(p)
  if p == "unlock" then
    rep("UnlockFrameRate()", function() return gm:UnlockFrameRate() end)
  else
    rep("SetFrameRateLimit(" .. p .. ")", function() return CppCall(G3D, "SetFrameRateLimit", p) end)
  end
  t0 = clock()
  count = 0
  say("P3: measuring phase='" .. tostring(p) .. "' for " .. WINDOW .. "s ...")
end

DBH.OnFrame(function()
  if done then return end
  frames = frames + 1
  if frames < 120 then return end   -- let the engine settle after boot

  if not started then
    started = true
    say("P3: === probe3 begin === (clock=" .. type(clock) .. ")")

    -- dump the sound-manager table API (it is a table, not userdata)
    local SND = (type(QDT) == "table") and QDT.COM_SOUND_MANAGER or nil
    say("P3: COM_SOUND_MANAGER type=" .. type(SND))
    if type(SND) == "table" then
      local ks = {}
      for k, v in pairs(SND) do ks[#ks + 1] = tostring(k) .. " [" .. type(v) .. "]" end
      table.sort(ks)
      say("P3: COM_SOUND_MANAGER entries (" .. #ks .. "):")
      for i = 1, #ks do say("P3:   " .. ks[i]) end
    end

    origLimit = rep("orig GetFrameRateLimit()", function() return CppCall(G3D, "GetFrameRateLimit") end)
    origVSync = rep("orig GetVSync()", function() return CppCall(G3D, "GetVSync") end)
    rep("SetVSync(false) for measurement", function() return CppCall(G3D, "SetVSync", false) end)

    if not clock then
      say("P3: no os.clock -> cannot measure FPS; aborting phases")
      done = true
      return
    end
    setPhase(PHASES[1]); idx = 1
    return
  end

  if idx >= 1 and clock then
    count = count + 1
    if clock() - t0 >= WINDOW then
      local fps = count / (clock() - t0)
      say(string.format("P3: phase='%s' -> %.1f fps (frames=%d)", tostring(PHASES[idx]), fps, count))
      if idx >= #PHASES then
        -- restore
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
        say("P3: === probe3 end ===")
        done = true
        return
      end
      idx = idx + 1
      setPhase(PHASES[idx])
    end
  end
end)
