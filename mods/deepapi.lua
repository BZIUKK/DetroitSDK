-- DBH mod: exercise the engine API the way the game's own scripts do.
--
-- Finding from the previous run: QDScript.<CLASS>[""] entries are *bare* handles
-- (getmetatable == nil), so `handle:Method()` does not work on them. The game's
-- scripts call CppCall(handle, "Method", ...) directly, and the CppCall census
-- gives us the argument shapes, e.g.
--     CppCall(QDScript.GS_3D_ENGINE[""], "GetFrameRateLimit")
--     CppCall(QDScript.GC_VARIABLE_CONTAINER[""], "GetVariableInt", name, owner)
-- QDR.GameManager is the one engine proxy that *does* carry a metatable (168
-- methods), so named variable access should go through it.
--
-- Everything is pcall-guarded and read-only.

local say = DBH.Log

local function svc(name)
  local c = QDScript and QDScript[name]
  if type(c) ~= "table" then return nil end
  return c[""]
end

-- Raw engine call. Returns value, or nil + error text.
local function raw(handle, method, ...)
  if handle == nil then return nil, "no handle" end
  local ok, v = pcall(CppCall, handle, method, ...)
  if not ok then return nil, tostring(v) end
  return v
end

local function report(label, v, err)
  if err then return say("DA: " .. label .. " ERR " .. err) end
  return say("DA: " .. label .. " = " .. tostring(v) .. " [" .. type(v) .. "]")
end

local function sortedKeys(t)
  local ks = {}
  for k in pairs(t) do ks[#ks + 1] = k end
  table.sort(ks, function(a, b) return tostring(a) < tostring(b) end)
  return ks
end

-- Getter names the census observed called with no arguments, so this matches
-- exactly what the scripts do.
local GETTERS = {
  { "GS_3D_ENGINE", {
      "GetFrameRateLimit", "GetVSync", "GetShadowQuality", "GetMotionBlurQuality",
      "GetParticleQuality", "GetTextureFiltering", "GetAmbientOcclusion",
      "GetDepthOfField", "GetDisplayQuality", "GetTextureQuality",
  } },
}

-- Human-readable variable names the census captured.
local VARS = {
  "iDifficultySet", "LockFrameRate", "TSDone",
  "iKeyBinding_Cross", "iKeyBinding_Square", "iKeyBinding_L1", "iKeyBinding_R1",
  "iKeyBinding_Move_Forward", "iKeyBinding_Move_Left", "iKeybinding_Switch_Cam",
}

local function doGetters()
  say("DA: --- zero-arg getters via CppCall ---")
  for _, grp in ipairs(GETTERS) do
    local handle = svc(grp[1])
    if handle == nil then
      say("DA: no handle for " .. grp[1])
    else
      for _, m in ipairs(grp[2]) do
        local v, e = raw(handle, m)
        report(grp[1] .. ":" .. m, v, e)
      end
    end
  end
end

local function doVars(proxy, label)
  say("DA: --- named variables via " .. label .. " ---")
  local methods = {
    "HasVariable", "GetVariableInt", "GetVariableBool", "GetVariableString",
    "GetVariableFloat", "HasGlobalVariable", "GetGlobalVariableInt",
  }
  for _, n in ipairs(VARS) do
    local parts = {}
    for _, m in ipairs(methods) do
      local ok, v = pcall(function() return proxy[m](proxy, n) end)
      parts[#parts + 1] = m .. "=" .. (ok and tostring(v) or "ERR")
    end
    say("DA: VAR " .. n .. "  " .. table.concat(parts, "  "))
  end
end

local function doTypeDescriptors()
  local ok, err = pcall(function()
    say("DA: --- QDT type descriptors ---")
    if type(QDT) ~= "table" then return say("DA: QDT=" .. type(QDT)) end
    local ks = sortedKeys(QDT)
    say("DA: QDT entries=" .. #ks)
    local lim = #ks
    if lim > 5 then lim = 5 end
    for i = 1, lim do
      local k = ks[i]
      local v = QDT[k]
      local line = "DA: QDT[" .. tostring(k) .. "]=" .. type(v)
      if type(v) == "table" then
        local fields = {}
        for kk in pairs(v) do
          fields[#fields + 1] = tostring(kk) .. ":" .. type(v[kk])
        end
        table.sort(fields)
        line = line .. " { " .. table.concat(fields, ", ") .. " }"
      end
      say(line)
    end
  end)
  if not ok then say("DA: QDT dump ERR " .. tostring(err)) end
end

local function doRoots()
  local ok, err = pcall(function()
    say("DA: --- roots ---")
    if type(QDR) ~= "table" then return say("DA: QDR=" .. type(QDR)) end
    say("DA: QDR keys: " .. table.concat(sortedKeys(QDR), ", "))
    local luna = QDR.Luna
    if type(luna) == "table" then
      say("DA: QDR.Luna: " .. table.concat(sortedKeys(luna), ", "))
    else
      say("DA: QDR.Luna=" .. type(luna))
    end
  end)
  if not ok then say("DA: roots ERR " .. tostring(err)) end
end

local function main()
  say("DA: === deep api begin ===")
  doRoots()
  doGetters()
  if type(QDR) == "table" and QDR.GameManager ~= nil then
    doVars(QDR.GameManager, "GameManager")
  end
  doTypeDescriptors()
  say("DA: === deep api end ===")
end

local ok, err = pcall(main)
if not ok then DBH.Log("DA: error: " .. tostring(err)) end
