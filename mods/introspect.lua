-- DBH introspection mod — dump the API surface exactly as Lua sees it.
--
-- Read-only: enumerates globals, tables and (if present) the debug library, and
-- reports through DBH.Log. Runs once at load. Bounded so a large namespace
-- cannot stall the loader.

-- Bounded logger (each DBH.Log is one flushed line).
local budget = 900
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

local function typename(v)
  local ty = type(v)
  if ty == "table" then
    local mt = getmetatable(v)
    if mt and type(mt.__index) == "table" then return "table<meta>" end
  end
  return ty
end

local function dump()
  L("INTROSPECT: === begin ===")
  L("INTROSPECT: version=" .. tostring(_VERSION))

  for _, n in ipairs({"string", "table", "math", "os", "io", "debug",
                      "package", "coroutine", "bit"}) do
    L("INTROSPECT: lib." .. n .. "=" .. type(_G[n]))
  end

  local names = sortedKeys(_G)
  L("INTROSPECT: globals=" .. #names)

  -- Native vs. Lua functions, when debug is available.
  local debug_ok = (type(debug) == "table" and type(debug.getinfo) == "function")
  for _, k in ipairs(names) do
    local v = _G[k]
    if type(v) == "function" and debug_ok then
      local info = debug.getinfo(v, "S")
      if info then
        L("INTROSPECT: F " .. tostring(k) .. " what=" .. tostring(info.what) ..
          " src=" .. tostring(info.source))
      end
    end
  end

  -- All globals, name = type.
  for _, k in ipairs(names) do
    L("INTROSPECT: G " .. tostring(k) .. "=" .. typename(_G[k]))
  end

  -- One level into every table global.
  for _, k in ipairs(names) do
    local v = _G[k]
    if type(v) == "table" and k ~= "_G" then
      local ks = sortedKeys(v)
      L("INTROSPECT: T " .. tostring(k) .. " n=" .. #ks)
      local lim = #ks
      if lim > 300 then lim = 300 end
      for i = 1, lim do
        local kk = ks[i]
        L("INTROSPECT:  " .. tostring(k) .. "." .. tostring(kk) .. "=" ..
          typename(rawget(v, kk)))
      end
      if #ks > lim then
        L("INTROSPECT:  " .. tostring(k) .. " (+" .. (#ks - lim) .. " more)")
      end
    end
  end

  if type(package) == "table" and type(package.loaded) == "table" then
    local ks = sortedKeys(package.loaded)
    L("INTROSPECT: package.loaded=" .. #ks)
    for _, k in ipairs(ks) do
      L("INTROSPECT:  loaded " .. tostring(k))
    end
  end

  if type(debug) == "table" then
    local ks = sortedKeys(debug)
    L("INTROSPECT: debug n=" .. #ks)
    for _, k in ipairs(ks) do
      L("INTROSPECT:  debug." .. tostring(k) .. "=" .. typename(debug[k]))
    end
  end

  L("INTROSPECT: === end ===")
end

local ok, err = pcall(dump)
if not ok then
  DBH.Log("INTROSPECT: error: " .. tostring(err))
end
DBH.Log("INTROSPECT: budget left=" .. budget)
