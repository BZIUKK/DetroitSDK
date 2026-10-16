-- DBH mod: deepen the named API.
--
-- Pass 3 showed QDScript.<CLASS>[""] is the class singleton; its methods live in
-- that object's metatable (the way QDR.GameManager carries its 168). This dumps
-- the metatables of the classes our CppCall census actually observed, and calls
-- the zero-argument getters that the census proves the scripts call that way
-- (e.g. GS_3D_ENGINE's GetFrameRateLimit, called as CppCall(svc, "GetFrameRateLimit")).
--
-- Read-only apart from the getters. Everything is pcall-guarded.

local say = DBH.Log

local function sortedKeys(t)
  local ks = {}
  for k in pairs(t) do ks[#ks + 1] = k end
  table.sort(ks, function(a, b) return tostring(a) < tostring(b) end)
  return ks
end

local function dumpMethods(label, obj, cap)
  say("DA: " .. label .. " type=" .. type(obj))
  if type(obj) ~= "userdata" and type(obj) ~= "table" then return nil end
  local mt = getmetatable(obj)
  if type(mt) ~= "table" then
    say("DA: " .. label .. " mt=" .. type(mt))
    return obj
  end
  local ks = sortedKeys(mt)
  say("DA: " .. label .. " methods=" .. #ks)
  local lim = #ks
  if cap and lim > cap then lim = cap end
  for i = 1, lim do
    local k = ks[i]
    say("DA:  " .. label .. "." .. tostring(k) .. "=" .. type(rawget(mt, k)))
  end
  if #ks > lim then say("DA:  " .. label .. " (+" .. (#ks - lim) .. " more)") end
  return obj
end

local CLASSES = {
  "GC_VARIABLE_CONTAINER", "GC_SCRIPT_CONTEXT", "GAME_ENGINE_SERVICE",
  "GS_3D_ENGINE", "GS_GLOBAL_VARIABLES", "GC_ACTOR", "GC_CHARACTER",
  "GC_BRAIN", "GC_CAMERA_SYSTEM", "GS_USER_ACTION_CONFIG", "GS_INPUT",
  "GCTRL_INPUT", "MESSAGE_SERVICE", "GC_ROOT_CONTROLLER",
  "GC_SCRIPT_EXPRESSIONS", "GS_GAME_CONFIG",
}

-- Getters the census saw invoked with no arguments, so this matches the scripts.
local ZEROARG = {
  { "GS_3D_ENGINE", {
      "GetFrameRateLimit", "GetTextureFiltering", "GetDepthOfField",
      "GetAmbientOcclusion", "GetDisplayQuality", "GetTextureQuality",
      "GetSubSurfaceScattering", "GetScreenSpaceReflection",
      "GetAllDisplayResolutionsString",
  } },
  { "GS_USER_ACTION_CONFIG", { "GetMparCount" } },
}

local function singleton(name)
  local c = QDScript and QDScript[name]
  if type(c) ~= "table" then
    say("DA: no class " .. name)
    return nil
  end
  return c[""]
end

local function main()
  say("DA: === deep api begin ===")
  local objs = {}
  for _, name in ipairs(CLASSES) do
    local obj = singleton(name)
    if obj ~= nil then objs[name] = dumpMethods(name, obj, 150) end
  end

  say("DA: --- zero-arg getters ---")
  for _, grp in ipairs(ZEROARG) do
    local obj = objs[grp[1]]
    if obj ~= nil then
      for _, m in ipairs(grp[2]) do
        local ok, v = pcall(function() return obj[m](obj) end)
        if ok then
          say("DA: GET " .. grp[1] .. ":" .. m .. " = " .. tostring(v) .. " [" .. type(v) .. "]")
        else
          say("DA: GET " .. grp[1] .. ":" .. m .. " ERR " .. tostring(v))
        end
      end
    end
  end
  say("DA: === deep api end ===")
end

local ok, err = pcall(main)
if not ok then DBH.Log("DA: error: " .. tostring(err)) end
