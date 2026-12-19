-- Runtime harness for the DBH boot chunk. Runs under the vendored Lua 5.1
-- interpreter with stubbed native bindings, so functional Lua API changes are
-- exercised without starting the game. Invoked by tools/check_lua_syntax.sh.

local root = assert(arg and arg[1], 'usage: lua boot_api.lua <repo-root>')

local logs = {}
local calls = {}
local values = {}
local fail_method = nil

local function CppCall(svc, method, ...)
  local args = { ... }
  calls[#calls + 1] = {
    svc = svc,
    method = method,
    args = args,
    n = select('#', ...),
  }
  if method == fail_method then error('stub failure') end
  return values[method]
end
_G.CppCall = CppCall

local service = {}
local vars_service = {}
_G.QDScript = {
  GS_GLOBAL_VARIABLES = { [''] = service },
  GC_VARIABLE_CONTAINER = { [''] = vars_service },
}

local binding_names = [[
  log handle ownerfor enter leave cppclear cppfaulted astats arecent adrain
  aconfig ahash interest ownerneed gamestate gamedrain provnext provreply
  provlang keydown logflush membase memptr memadd memdiff meminmodule memu8
  memu32 memu64 memf32 memf32s memfindvt memw8 memw32 memwf32 memwf32s
  fileread filewrite frametimems fps memvalid memscan memat memu64at memf32at
  fileexists filedelete numlock timems seqsubst seqpatch seqclear seqrules
  seqapplied scriptreplace modmsg navpath navpoint navavailable version
]]
local known = {}
for name in binding_names:gmatch('%S+') do known[name] = true end

local function api(name)
  if name == 0 then
    return function() return nil, nil end
  end
  if name == -1 then
    return function() end
  end
  if name == 'log' then
    return function(msg) logs[#logs + 1] = tostring(msg) end
  end
  if name == 'version' then
    return function() return 'test' end
  end
  if known[name] then
    return function() return nil end
  end
  return nil
end

local chunk, err = loadfile(root .. '/src/DBHook/lua/boot.lua')
assert(chunk, err)
local loaded, result = pcall(chunk, api)
assert(loaded, 'boot.lua failed: ' .. tostring(result))
assert(result == true, 'boot.lua returned ' .. tostring(result))

local checks = 0
local function check(cond, msg)
  checks = checks + 1
  if not cond then error('boot_api: ' .. msg, 2) end
end

-- Loader/bridge accessors replace direct use of underscore fields.
check(DBH.IsBooting() == true, 'IsBooting should reflect _booting during boot')
DBH._frame = 42
check(DBH.GetFrame() == 42, 'GetFrame should return _frame')
check(DBH.GetCurrentMod() == nil, 'GetCurrentMod should be nil outside a mod')
DBH._loading = 'api_test'
check(DBH.GetCurrentMod() == 'api_test', 'GetCurrentMod should return _loading')
DBH._loading = nil
DBH._frame = 0
check(DBH.version == 'test', 'version binding should reach DBH.version')

-- DBH.Dev and compatibility aliases.
check(type(DBH.Dev) == 'table', 'DBH.Dev table missing')
check(DBH.Nav == DBH.Dev.Nav, 'DBH.Nav should alias DBH.Dev.Nav')
check(DBH.Handle == DBH.Dev.Handle, 'DBH.Handle should alias DBH.Dev.Handle')
check(DBH.OwnerFor == DBH.Dev.OwnerFor, 'DBH.OwnerFor should alias DBH.Dev.OwnerFor')
check(DBH.OwnerOf == DBH.Dev.OwnerOf, 'DBH.OwnerOf should alias DBH.Dev.OwnerOf')
check(DBH.GetVariable == DBH.Dev.GetVariable, 'DBH.GetVariable should alias DBH.Dev.GetVariable')
check(DBH.HasVariable == DBH.Dev.HasVariable, 'DBH.HasVariable should alias DBH.Dev.HasVariable')
check(DBH.SetVariable == DBH.Dev.SetVariable, 'DBH.SetVariable should alias DBH.Dev.SetVariable')

-- Named globals expose explicit typed methods, never a generic guessing read.
check(DBH.Game.GetGlobal == nil, 'generic GetGlobal fallback should be gone')
check(type(DBH.Game.GetGlobalInt) == 'function', 'GetGlobalInt missing')
check(type(DBH.Game.GetGlobalBool) == 'function', 'GetGlobalBool missing')
check(type(DBH.Game.GetGlobalFloat) == 'function', 'GetGlobalFloat missing')
check(type(DBH.Game.GetGlobalString) == 'function', 'GetGlobalString missing')
check(type(DBH.Game.SetGlobalInt) == 'function', 'SetGlobalInt missing')
check(type(DBH.Game.SetGlobalBool) == 'function', 'SetGlobalBool missing')
check(type(DBH.Game.SetGlobalFloat) == 'function', 'SetGlobalFloat missing')
check(type(DBH.Game.SetGlobalString) == 'function', 'SetGlobalString missing')
check(type(DBH.Game.SetGlobal) == 'function', 'SetGlobal missing')

-- Boot guard: each surface warns once, independent of the others; no CppCall.
local before = #logs
calls = {}
check(DBH.Game.GetGlobalInt('i') == nil, 'global guard should return nil while booting')
check(DBH.Game.GetGlobalBool('b') == nil, 'global guard should return nil while booting')
check(DBH.Game.GetGlobalFloat('f') == nil, 'global guard should return nil while booting')
check(DBH.Game.GetGlobalString('s') == nil, 'global guard should return nil while booting')
local ok_boot, reason_boot = DBH.Game.SetGlobal('i', 1)
check(ok_boot == false and type(reason_boot) == 'string', 'global setter guard should fail while booting')
check(DBH.Game.Vars.GetFloat('g', 'holder') == nil, 'Vars guard should return nil while booting')
check(DBH.Game.Camera.IsReady() == false, 'Camera guard should return false while booting')
local ok_cam, reason_cam = DBH.Dev.Camera.SetFreeCam(true)
check(ok_cam == false and type(reason_cam) == 'string', 'Dev.Camera guard should fail while booting')
check(#calls == 0, 'boot guards must not reach CppCall')
check(#logs == before + 4, 'each guarded surface should warn exactly once')
check(logs[before + 1]:find('DBH.Game.GetGlobal*', 1, true) ~= nil, 'global warning text')
check(logs[before + 2]:find('DBH.Game.Vars', 1, true) ~= nil, 'Vars warning text')
check(logs[before + 3]:find('DBH.Game.Camera', 1, true) ~= nil, 'Camera warning text')
check(logs[before + 4]:find('DBH.Dev.Camera', 1, true) ~= nil, 'Dev.Camera warning text')

-- Guard warnings stay one per surface even when called again.
before = #logs
DBH.Game.GetGlobalString('s')
DBH.Game.Camera.IsReady()
check(#logs == before, 'boot warnings should only be logged once per surface')

DBH._booting = false
values.GetVariableInt = 7
values.GetVariableBool = true
values.GetVariableFloat = 1.5
values.GetVariableString = 'text'

-- Typed getters call exactly one matching method and pass the service/name.
calls = {}
check(DBH.Game.GetGlobalInt('i') == 7, 'GetGlobalInt value')
check(#calls == 1 and calls[1].svc == service and calls[1].method == 'GetVariableInt'
  and calls[1].args[1] == 'i' and calls[1].n == 1, 'GetGlobalInt call shape')

calls = {}
check(DBH.Game.GetGlobalBool('b') == true, 'GetGlobalBool value')
check(#calls == 1 and calls[1].method == 'GetVariableBool' and calls[1].args[1] == 'b',
  'GetGlobalBool call shape')

calls = {}
check(DBH.Game.GetGlobalFloat('f') == 1.5, 'GetGlobalFloat value')
check(#calls == 1 and calls[1].method == 'GetVariableFloat' and calls[1].args[1] == 'f',
  'GetGlobalFloat call shape')

calls = {}
check(DBH.Game.GetGlobalString('s') == 'text', 'GetGlobalString value')
check(#calls == 1 and calls[1].method == 'GetVariableString' and calls[1].args[1] == 's',
  'GetGlobalString call shape')

-- No guessing fallback: when the chosen getter returns nil, the others are not tried.
values.GetVariableInt = nil
calls = {}
check(DBH.Game.GetGlobalInt('missing') == nil, 'missing int should be nil')
check(#calls == 1 and calls[1].method == 'GetVariableInt', 'int read must not try other getters')
values.GetVariableInt = 7

-- Invalid name and unavailable store fail without a CppCall.
calls = {}
check(DBH.Game.GetGlobalInt(5) == nil and #calls == 0, 'non-string global name should not call')
QDScript.GS_GLOBAL_VARIABLES = {}
check(DBH.Game.GetGlobalInt('i') == nil and #calls == 0, 'missing global store should not call')
QDScript.GS_GLOBAL_VARIABLES = { [''] = service }

-- Typed setters dispatch to the matching method and return true, method.
calls = {}
local ok, method = DBH.Game.SetGlobalInt('i', 3)
check(ok == true and method == 'SetVariableInt', 'SetGlobalInt return')
check(#calls == 1 and calls[1].svc == service and calls[1].method == 'SetVariableInt'
  and calls[1].args[1] == 'i' and calls[1].args[2] == 3, 'SetGlobalInt call shape')

calls = {}
ok, method = DBH.Game.SetGlobalBool('b', false)
check(ok == true and method == 'SetVariableBool', 'SetGlobalBool return')
check(#calls == 1 and calls[1].method == 'SetVariableBool'
  and calls[1].args[1] == 'b' and calls[1].args[2] == false, 'SetGlobalBool call shape')

calls = {}
ok, method = DBH.Game.SetGlobalFloat('f', 2.25)
check(ok == true and method == 'SetVariableFloat', 'SetGlobalFloat return')
check(#calls == 1 and calls[1].method == 'SetVariableFloat'
  and calls[1].args[1] == 'f' and calls[1].args[2] == 2.25, 'SetGlobalFloat call shape')

calls = {}
ok, method = DBH.Game.SetGlobalString('s', 'new')
check(ok == true and method == 'SetVariableString', 'SetGlobalString return')
check(#calls == 1 and calls[1].method == 'SetVariableString'
  and calls[1].args[1] == 's' and calls[1].args[2] == 'new', 'SetGlobalString call shape')

-- Convenience setter dispatches by Lua value type.
calls = {}
check(DBH.Game.SetGlobal('v', 4) == true, 'SetGlobal int dispatch')
check(DBH.Game.SetGlobal('v', 4.5) == true, 'SetGlobal float dispatch')
check(DBH.Game.SetGlobal('v', true) == true, 'SetGlobal bool dispatch')
check(DBH.Game.SetGlobal('v', 'x') == true, 'SetGlobal string dispatch')
check(#calls == 4 and calls[1].method == 'SetVariableInt'
  and calls[2].method == 'SetVariableFloat' and calls[3].method == 'SetVariableBool'
  and calls[4].method == 'SetVariableString', 'SetGlobal dispatch chain')

-- Value validation fails before any CppCall.
calls = {}
local bad = {
  { 'SetGlobalInt', 1.5 }, { 'SetGlobalInt', '1' },
  { 'SetGlobalInt', math.huge }, { 'SetGlobalInt', -math.huge },
  { 'SetGlobalInt', 0 / 0 }, { 'SetGlobalBool', 1 },
  { 'SetGlobalFloat', math.huge }, { 'SetGlobalFloat', 0 / 0 },
  { 'SetGlobalString', 1 }, { 'SetGlobal', {} }, { 'SetGlobal', math.huge },
}
for i = 1, #bad do
  local f = DBH.Game[bad[i][1]]
  local good, why = f('x', bad[i][2])
  check(good == false and type(why) == 'string', bad[i][1] .. ' should reject bad value')
end
local good_name, why_name = DBH.Game.SetGlobalInt(5, 1)
check(good_name == false and type(why_name) == 'string', 'SetGlobalInt should reject bad name')
check(#calls == 0, 'invalid values/names must not reach CppCall')

-- CppCall faults become nil/false+reason, not Lua errors.
fail_method = 'GetVariableInt'
check(DBH.Game.GetGlobalInt('i') == nil, 'getter CppCall fault should return nil')
fail_method = 'SetVariableInt'
local good_err, why_err = DBH.Game.SetGlobalInt('i', 1)
fail_method = nil
check(good_err == false and type(why_err) == 'string'
  and why_err:find('stub failure', 1, true) ~= nil, 'setter CppCall fault should return false, reason')

-- Deprecated top-level aliases keep int semantics for reads and value dispatch for writes.
calls = {}
check(DBH.GlobalVariable('i') == 7, 'DBH.GlobalVariable value')
check(#calls == 1 and calls[1].method == 'GetVariableInt', 'DBH.GlobalVariable should read int')
calls = {}
ok, method = DBH.SetGlobalVariable('i', 5)
check(ok == true and method == 'SetVariableInt', 'DBH.SetGlobalVariable int write')
check(#calls == 1 and calls[1].method == 'SetVariableInt', 'DBH.SetGlobalVariable call shape')

-- Generic GUID-keyed Vars remains intact.
calls = {}
local holder = {}
check(DBH.Game.Vars.GetFloat('guid', holder) == 1.5, 'Vars.GetFloat value')
check(#calls == 1 and calls[1].svc == vars_service and calls[1].method == 'GetVariableFloat'
  and calls[1].args[1] == 'guid' and calls[1].args[2] == holder, 'Vars.GetFloat call shape')

-- Dev owner snapshot returns a copy of the internal table.
DBH._owners = { ['0x1'] = { foo = { owner = 'o', method = 'm', hits = 1 } } }
local owners = DBH.Dev.GetOwners()
check(owners['0x1'].foo.owner == 'o', 'Dev.GetOwners copies entries')
check(owners['0x1'] ~= DBH._owners['0x1'], 'Dev.GetOwners returns a copy')

print(string.format('boot_api: OK (%d checks)', checks))
