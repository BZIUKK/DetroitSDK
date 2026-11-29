-- DBH mod: read live game state through the engine's OWN Lua API.
--
-- Pass 2 showed that mods do not need the CppCall bridge to reach the engine:
--   * QDR.GameManager is the live GameManager userdata, with 168 methods that are
--     the exact getters the game's scripts call (GetVariableInt/Float/Bool/String,
--     HasVariable, DumpVariables, GetDifficultyLevel, GetCurrentStoryBoard,
--     GetWorld, GetNbrActiveMpars, ...).
--   * QDScript.<CLASS> = { [""] = <singleton userdata>, __count__ = <live count> }.
--
-- This mod proves it end to end: a one-shot capability probe at load, then a
-- periodic read of real game values from the frame callback. Every engine call is
-- pcall-guarded so a bad arity can never take the game down.

local say = DBH.Log
local function rep(label, fn)
  local ok, v = pcall(fn)
  if ok then
    say("GS: " .. label .. " = " .. tostring(v) .. " [" .. type(v) .. "]")
    return v
  end
  say("GS: " .. label .. " ERR " .. tostring(v))
  return nil
end

local gm = (type(QDR) == "table") and QDR.GameManager or nil

local function sortedKeys(t)
  local ks = {}
  for k in pairs(t) do ks[#ks + 1] = k end
  table.sort(ks, function(a, b) return tostring(a) < tostring(b) end)
  return ks
end

local function probe()
  say("GS: === probe begin ===")
  say("GS: GameManager type=" .. type(gm))
  if type(gm) ~= "userdata" then say("GS: no GameManager"); return end

  -- Full method surface (pass 2 only listed the first 80).
  local mt = getmetatable(gm)
  if type(mt) == "table" then
    local ks = sortedKeys(mt)
    say("GS: GameManager methods=" .. #ks)
    for i = 1, #ks do say("GS:  m." .. tostring(ks[i])) end
  end

  -- Zero-arg getters: read real values.
  rep("GetID", function() return gm:GetID() end)
  rep("GetName", function() return gm:GetName() end)
  rep("GetType", function() return gm:GetType() end)
  rep("KernelVersion", function() return gm:GetKernelVersionString() end)
  rep("SystemLang", function() return gm:GetSystemLanguage() end)
  rep("SubtitleLang", function() return gm:GetSubtitleLanguage() end)
  rep("AudioLang", function() return gm:GetAudioLanguage() end)
  rep("IhmLang", function() return gm:GetIhmLanguage() end)
  rep("Difficulty", function() return gm:GetDifficultyLevel() end)
  rep("Storyboard", function() return gm:GetCurrentStoryBoard() end)
  rep("ProdStoryboard", function() return gm:GetProductionStoryboard() end)
  rep("NbrActiveMpars", function() return gm:GetNbrActiveMpars() end)
  rep("NbrWaitingTrophies", function() return gm:GetNbrWaitingTrophies() end)
  rep("WorldContainers", function() return gm:GetWorldRunningContainersCount() end)
  rep("UserMasterVolume", function() return gm:GetUserMasterVolume() end)
  rep("UserMusicVolume", function() return gm:GetUserMusicVolume() end)
  rep("UserSoundVolume", function() return gm:GetUserSoundVolume() end)
  rep("UserVoiceVolume", function() return gm:GetUserVoiceVolume() end)
  rep("MainPad", function() return gm:GetMainPad() end)
  rep("GetWorld", function() return gm:GetWorld() end)
  rep("GetDisplay", function() return gm:GetDisplay() end)
  rep("GetGameManagerById('')", function() return gm:GetGameManagerById("") end)

  -- Live instance counts straight out of the class registry.
  if type(QDScript) == "table" then
    for _, n in ipairs({ "GC_ACTOR", "GC_CHARACTER", "GC_BRAIN", "GC_CAMERA_SYSTEM",
                         "GAME_ENGINE_SERVICE", "AI_CORE_SERVICE", "GCTRL_INPUT",
                         "GC_GAME_MANAGER", "GC_SCRIPT_CONTEXT" }) do
      local c = QDScript[n]
      if type(c) == "table" then
        rep("class." .. n .. ".__count__", function() return c.__count__ end)
        rep("class." .. n .. "['']", function() return c[""] end)
      end
    end
  end

  -- Does the engine offer a variable listing?
  rep("DumpVariables", function() return gm:DumpVariables() end)
  rep("FullDump", function() return gm:FullDump() end)

  say("GS: === probe end ===")
end

-- Periodic live read: these are the values we want to watch change.
local ticks = 0
local function frame()
  ticks = ticks + 1
  if ticks % 300 ~= 0 then return end
  if type(gm) ~= "userdata" then return end
  local difficulty = rep("live.Difficulty", function() return gm:GetDifficultyLevel() end)
  local storyboard = rep("live.Storyboard", function() return gm:GetCurrentStoryBoard() end)
  local mpars = rep("live.Mpars", function() return gm:GetNbrActiveMpars() end)
  local containers = rep("live.Containers", function() return gm:GetWorldRunningContainersCount() end)
  local actors = rep("live.Actors", function() return QDScript and QDScript.GC_ACTOR and QDScript.GC_ACTOR.__count__ end)
  local chars = rep("live.Characters", function() return QDScript and QDScript.GC_CHARACTER and QDScript.GC_CHARACTER.__count__ end)
  say("GS: state difficulty=" .. tostring(difficulty) ..
      " storyboard=" .. tostring(storyboard) ..
      " mpars=" .. tostring(mpars) ..
      " containers=" .. tostring(containers) ..
      " actors=" .. tostring(actors) ..
      " characters=" .. tostring(chars))
end

pcall(probe)
if type(DBH) == "table" and type(DBH.OnFrame) == "function" then DBH.OnFrame(frame) end
