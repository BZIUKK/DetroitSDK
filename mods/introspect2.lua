-- DBH introspection pass 2 — the real script API surface.
--
-- Pass 1 found: QDScript (2872 class descriptors), QDR (FX/Luna/GameManager),
-- QDT/QDTmp, controllerMT, a live `debug` library, a script debugger
-- (AddBreakpoint/ForceBreak/...), and file I/O (ReadBufferFromFile/
-- WriteBufferToFile). This pass dumps those structures specifically.
--
-- Read-only: no native function is called. Bounded.

local budget = 4000
local function L(s)
  if budget <= 0 then return end
  budget = budget - 1
  DBH.Log(s)
end

local function sortedKeys(t)
  local ks = {}
  for k in pairs(t) do ks[#ks + 1] = k end
  table.sort(ks, function(a, b) return tostring(a) < tostring(b) end)
  return ks
end

-- One line per `perLine` names, so 2872 classes cost ~360 lines not 2872.
local function chunkNames(prefix, names, perLine)
  for i = 1, #names, perLine do
    local parts = {}
    local last = i + perLine - 1
    if last > #names then last = #names end
    for j = i, last do parts[#parts + 1] = tostring(names[j]) end
    L(prefix .. table.concat(parts, " "))
  end
end

local function dumpTable(label, t, maxn)
  if type(t) ~= "table" then
    L("IX2: " .. label .. " type=" .. type(t))
    return
  end
  local ks = sortedKeys(t)
  local lim = maxn or 60
  if lim > #ks then lim = #ks end
  L("IX2: " .. label .. " n=" .. #ks)
  for i = 1, lim do
    local k = ks[i]
    L("IX2:   " .. label .. "." .. tostring(k) .. "=" .. type(rawget(t, k)))
  end
  if #ks > lim then L("IX2:   " .. label .. " (+" .. (#ks - lim) .. " more)") end
end

-- Dump a class the way the scripts see it: own fields, metatable, __index.
local function dumpClass(name, c)
  L("IX2: === class " .. name .. " type=" .. type(c))
  if type(c) ~= "table" then return end
  dumpTable(name, c, 60)
  local mt = getmetatable(c)
  if mt ~= nil then
    dumpTable(name .. ".mt", mt, 60)
    if type(mt) == "table" and type(rawget(mt, "__index")) == "table" then
      dumpTable(name .. ".mt.__index", rawget(mt, "__index"), 120)
    end
    if type(mt) == "table" and type(rawget(mt, "__newindex")) == "table" then
      dumpTable(name .. ".mt.__newindex", rawget(mt, "__newindex"), 40)
    end
  end
end

local function main()
  L("IX2: === pass 2 begin ===")

  if type(debug) == "table" then dumpTable("debug", debug, 40) end
  dumpTable("QDR", QDR, 40)
  dumpTable("QDT", QDT, 80)
  dumpTable("QDTmp", QDTmp, 40)
  dumpTable("controllerMT", controllerMT, 40)

  if type(QDR) == "table" then
    dumpTable("QDR.Luna", QDR.Luna, 60)
    dumpTable("QDR.FX", QDR.FX, 60)
    dumpTable("QDR.__goCpt", QDR.__goCpt, 60)
    local gm = QDR.GameManager
    L("IX2: QDR.GameManager type=" .. type(gm))
    if type(gm) == "userdata" then
      local mt = getmetatable(gm)
      dumpTable("QDR.GameManager.mt", mt, 80)
      if type(mt) == "table" and type(rawget(mt, "__index")) == "table" then
        dumpTable("QDR.GameManager.mt.__index", rawget(mt, "__index"), 80)
      end
    end
  end

  -- Full class registry.
  if type(QDScript) == "table" then
    local ks = sortedKeys(QDScript)
    local tables, others = 0, 0
    for _, k in ipairs(ks) do
      if type(rawget(QDScript, k)) == "table" then tables = tables + 1
      else others = others + 1 end
    end
    L("IX2: QDScript classes=" .. #ks .. " tables=" .. tables .. " others=" .. others)
    chunkNames("IX2: CLASS ", ks, 8)
  else
    L("IX2: QDScript missing")
  end

  for _, name in ipairs({
    "GAME_ENGINE_SERVICE", "AI_CORE_SERVICE", "GCTRL_INPUT",
    "GC_ACTOR", "GC_CHARACTER", "GC_BRAIN", "GC_CAMERA_SYSTEM",
    "GC_SCRIPT", "GCP_SCRIPT_EVENT", "GC_ACTOR_ARCHETYPE",
  }) do
    local c = (type(QDScript) == "table") and QDScript[name] or nil
    if c ~= nil then dumpClass(name, c) end
  end

  L("IX2: === pass 2 end === budget left=" .. budget)
end

local ok, err = pcall(main)
if not ok then DBH.Log("IX2: error: " .. tostring(err)) end
