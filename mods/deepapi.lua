-- DBH mod: find the working path to engine state (read-only).
--
-- Context from the census, which gives us the real arities:
--   GS_GLOBAL_VARIABLES (0x83B95CA0)  AddVariableInt(str,num) SetVariableInt(str,num)
--                                     SetVariableBool(str,bool) GetVariableInt(..)
--                                     -> holds iKeyBinding_*, iDifficultySet, iControllerType, bIs*
--   GC_VARIABLE_CONTAINER (0x83460760) Get/Set*Variable*(str,[value,]lud)  HasVariable(str,lud)
--                                     -> script-context store (LockFrameRate, TSDone, iCount)
--   GS_3D_ENGINE (0x802683F0)          every Get* is zero-argument
--
-- Last run: QDR.GameManager:GetVariableInt(name) returned 7777 for *every* name
-- and GetVariableFloat returned 666.00299 - i.e. constants, so that proxy's
-- variable methods are stubs. This checks the direct paths and the owner
-- argument.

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

local GV, VC, SC, G3D = qd("GS_GLOBAL_VARIABLES"), qd("GC_VARIABLE_CONTAINER"),
                         qd("GC_SCRIPT_CONTEXT"), qd("GS_3D_ENGINE")
local GM = (type(QDR) == "table") and QDR.GameManager or nil

local NAMES = { "iDifficultySet", "iControllerType", "iKeyBinding_Cross",
                "bIsCircleAndCrossInverted", "bIsDeviant", "bStress",
                "DBH_NO_SUCH_VARIABLE" }

local function globals()
  say("DA: === GS_GLOBAL_VARIABLES: GetVariableInt ===")
  for _, n in ipairs(NAMES) do
    try("GV.GetVariableInt(" .. n .. ")", GV, "GetVariableInt", n)
    try("GV.GetVariableInt(" .. n .. ",gv)", GV, "GetVariableInt", n, GV)
  end
end

local function container()
  say("DA: === GC_VARIABLE_CONTAINER: owner matrix ===")
  local owners = {
    { "vc", VC }, { "sc", SC }, { "gv", GV }, { "gm", GM },
  }
  local names = { "LockFrameRate", "TSDone", "iCount", "DBH_NO_SUCH_VARIABLE" }
  for _, o in ipairs(owners) do
    for _, n in ipairs(names) do
      local tag = "VC owner=" .. o[1] .. " " .. n
      try(tag .. " HasVariable", VC, "HasVariable", n, o[2])
      try(tag .. " GetVariableBool", VC, "GetVariableBool", n, o[2])
    end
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
  for i = 1, 3 do
    local k = ks[i]
    local d = QDT[k]
    if type(d) == "table" then
      -- These are plain Lua functions on the descriptor, not engine calls.
      if type(d.GetType) == "function" then
        local ok, v = pcall(function() return d.GetType() end)
        say("DA: QDT." .. k .. ".GetType() -> " .. (ok and tostring(v) or ("ERR " .. tostring(v))))
      end
      if type(d.GetIdFromName) == "function" then
        local ok, v = pcall(function() return d.GetIdFromName(k) end)
        say("DA: QDT." .. k .. ".GetIdFromName(self) -> " .. (ok and tostring(v) or ("ERR " .. tostring(v))))
      end
    end
  end
end

local function main()
  say("DA: === probe begin ===")
  say("DA: handles gv=" .. tostring(GV) .. " vc=" .. tostring(VC) ..
      " sc=" .. tostring(SC) .. " g3d=" .. tostring(G3D))
  globals()
  container()
  gfx()
  qdt()
  say("DA: === probe end ===")
end

local ok, err = pcall(main)
if not ok then DBH.Log("DA: error: " .. tostring(err)) end
