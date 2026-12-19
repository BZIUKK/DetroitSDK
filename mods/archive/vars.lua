-- vars.lua - read-only probe for named engine variables.
--
-- Every read here goes through the owner object the *engine itself* passed when
-- the game read or wrote that variable. DBHook records those bindings and
-- republishes them to DBH.Dev.GetOwners() every few seconds, so a name only
-- resolves once the game has actually touched it. Nothing in this file invents
-- a handle: see docs/history/phase3-journal.md S18.2 for why that rule exists.

local INTERVAL = 300  -- frames between sweeps (~5 s at 60 fps)

local names = {
  'LockFrameRate', 'TSDone', 'SceneStart', 'SceneActivated', 'iCount',
  'iDifficultySet', 'iControllerType', 'bIsDeviant', 'bIsDamaged', 'bStress',
  'bIsCircleAndCrossInverted', 'Listener_NearbyDistance',
}

-- The owner-less global store takes just the name and only holds a variable
-- after the game has added it, which is well after boot.
local globals = {
  'iDifficultySet', 'iControllerType', 'bStress', 'bIsDeviant',
  'bIsCircleAndCrossInverted', 'LockFrameRate',
}

-- Explicit types for the owner-less globals. The store has one getter per
-- type; guessing by trying them in order can read an int placeholder from a
-- bool/float slot, so each name declares the type it actually holds.
local global_types = {
  iDifficultySet = 'int',
  iControllerType = 'int',
  bStress = 'bool',
  bIsDeviant = 'bool',
  bIsCircleAndCrossInverted = 'bool',
  LockFrameRate = 'int',
}

local last = {}
local tick = 0
local announced = false

local function fmt(v)
  if type(v) == 'number' then return string.format('%.6g', v) end
  return tostring(v)
end

local function owners()
  local f = DBH.Dev and DBH.Dev.GetOwners
  if type(f) == 'function' then return f() end
  return DBH._owners or {}
end

local function owners_version()
  local f = DBH.Dev and DBH.Dev.GetOwnersVersion
  if type(f) == 'function' then return f() end
  return tonumber(DBH._owners_version) or 0
end

local function get_variable(name)
  local f = (DBH.Dev and DBH.Dev.GetVariable) or DBH.GetVariable
  return f(name)
end

local function get_global(name)
  local typ = global_types[name]
  local method = ({
    int = 'GetGlobalInt',
    bool = 'GetGlobalBool',
    float = 'GetGlobalFloat',
    string = 'GetGlobalString',
  })[typ]
  local f = method and DBH.Game and DBH.Game[method]
  if type(f) ~= 'function' then
    -- Older DLLs only expose the int alias; it is only correct for ints.
    if typ == 'int' and type(DBH.GlobalVariable) == 'function' then
      f = DBH.GlobalVariable
    else
      return nil, 'no-api'
    end
  end
  local ok, v = pcall(f, name)
  if not ok then return nil, tostring(v) end
  return v
end

local function bindingCount()
  local n = 0
  for _, vars in pairs(owners()) do
    for _ in pairs(vars) do n = n + 1 end
  end
  return n
end

DBH.OnFrame(function(frame)
  tick = tick + 1
  if tick % INTERVAL ~= 0 then return end

  if not announced then
    DBH.Log('VAR: watch start, ' .. bindingCount() .. ' observed binding(s), owners version '
            .. tostring(owners_version()))
    announced = true
  end

  for i = 1, #names do
    local name = names[i]
    local ok, v, svc, method = pcall(get_variable, name)
    local text
    if not ok then
      text = 'call-error ' .. tostring(v)
    elseif v == nil then
      text = 'unresolved (' .. tostring(svc) .. ')'
    else
      text = fmt(v) .. '  [' .. tostring(svc) .. ' ' .. tostring(method) .. ']'
    end
    if last[name] ~= text then
      last[name] = text
      DBH.Log('VAR: ' .. name .. ' = ' .. text)
    end
  end

  for i = 1, #globals do
    local name = globals[i]
    local ok, v = pcall(get_global, name)
    local text = (ok and v ~= nil) and fmt(v) or 'nil'
    local key = 'GV:' .. name
    if last[key] ~= text then
      last[key] = text
      DBH.Log('VAR: global ' .. name .. ' = ' .. text)
    end
  end
end)
