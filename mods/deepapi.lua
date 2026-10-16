-- DBH mod: read engine state via owner-less calls only (read-only).
--
-- HARD RULE for probes: only call a method with an arity the CppCall census has
-- observed the game itself use. The previous version guessed an owner for
-- GC_VARIABLE_CONTAINER:HasVariable(str,lud) and passed a service handle where
-- the engine expected a game object; it dereferenced it and killed the process.
-- Positions with a `lud` argument are only safe once we know the real object,
-- which the census now records as `owner=0x...`.
--
-- Everything called here is owner-less in the census:
--   GAME_ENGINE_SERVICE   HasGlobalVariable(str)  GetGlobalVariableInt(str)
--   GS_GLOBAL_VARIABLES   GetVariableInt(str)
--   GS_3D_ENGINE          Get*(...)  -- no arguments at all

local say = DBH.Log

local function qd(name)
  local c = QDScript and QDScript[name]
  if type(c) ~= "table" then return nil end
  return c[""]
end

local function try(label, handle, method, ...)
  if handle == nil then return say("DA: " .. label .. " -> no handle") end
  local ok, v = pcall(CppCall, handle, method, ...)
  if ok then
    say("DA: " .. label .. " -> " .. tostring(v) .. " [" .. type(v) .. "]")
  else
    say("DA: " .. label .. " -> ERR " .. tostring(v))
  end
end

local function sortedKeys(t)
  local ks = {}
  for k in pairs(t) do ks[#ks + 1] = k end
  table.sort(ks, function(a, b) return tostring(a) < tostring(b) end)
  return ks
end

local GES = qd("GAME_ENGINE_SERVICE")
local GV = qd("GS_GLOBAL_VARIABLES")
local G3D = qd("GS_3D_ENGINE")

-- Every readable variable name the census has captured.
local NAMES = {
  "iDifficultySet", "iControllerType",
  "iKeyBinding_Cross", "iKeyBinding_Cross_Choice", "iKeyBinding_Square",
  "iKeyBinding_Square_Choice", "iKeyBinding_Triangle", "iKeyBinding_Triangle_Choice",
  "iKeyBinding_Circle", "iKeyBinding_L1", "iKeyBinding_R1", "iKeyBinding_L2",
  "iKeyBinding_R2", "iKeyBinding_Move_Forward", "iKeyBinding_Move_Left",
  "iKeyBinding_Move_Right", "iKeybinding_Switch_Cam",
  "bIsCircleAndCrossInverted", "bIsDeviant", "bStress",
  "LockFrameRate", "TSDone", "SceneStart", "SceneActivated", "iCount",
}

local function globals()
  say("DA: === GAME_ENGINE_SERVICE (owner-less) ===")
  for _, n in ipairs(NAMES) do
    try("GES.HasGlobalVariable(" .. n .. ")", GES, "HasGlobalVariable", n)
  end
  for _, n in ipairs(NAMES) do
    try("GES.GetGlobalVariableInt(" .. n .. ")", GES, "GetGlobalVariableInt", n)
  end
  say("DA: === GS_GLOBAL_VARIABLES (owner-less) ===")
  for _, n in ipairs(NAMES) do
    try("GV.GetVariableInt(" .. n .. ")", GV, "GetVariableInt", n)
  end
end

local function gfx()
  say("DA: === GS_3D_ENGINE getters ===")
  local getters = {
    "GetFrameRateLimit", "GetVSync", "GetShadowQuality", "GetMotionBlurQuality",
    "GetParticleQuality", "GetTextureFiltering", "GetAmbientOcclusion",
    "GetDepthOfField", "GetDisplayQuality", "GetTextureQuality", "GetDisplayMode",
    "GetBrightness", "GetResolutionScaling", "GetCASSharpen", "GetModelQuality",
    "GetVolumetricLighting", "GetBloom", "GetSubSurfaceScattering",
    "GetScreenSpaceReflection",
  }
  for _, m in ipairs(getters) do
    try("G3D." .. m .. "()", G3D, m)
  end
end

local function qdt()
  say("DA: === QDT inventory ===")
  if type(QDT) ~= "table" then return say("DA: QDT=" .. type(QDT)) end
  local ks = sortedKeys(QDT)
  say("DA: QDT entries=" .. #ks)
  for i = 1, #ks do
    say("DA: QDTKEY " .. tostring(ks[i]))
  end
end

local function main()
  say("DA: === probe begin (safe) ===")
  globals()
  gfx()
  qdt()
  say("DA: === probe end ===")
end

local ok, err = pcall(main)
if not ok then DBH.Log("DA: error: " .. tostring(err)) end
