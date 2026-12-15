local api = ...
-- Bindings are looked up by name (see lua_api.inc), so a missing or misspelled
-- entry fails the bootstrap with a clear message instead of silently shifting
-- every later function one slot.
local function get(name)
  local fn = api(name)
  if not fn then
    error('DBH bootstrap: native binding "' .. name .. '" is missing', 2)
  end
  return fn
end
local log, handle, ownerfor, enter, leave, cppclear, cppfaulted,
  astats, arecent, adrain, aconfig, ahash, interest, ownerneed,
  gamestate, gamedrain, provnext, provreply, provlang, keydown, logflush,
  membase, memptr, memadd, memdiff, meminmodule,
  memu8, memu32, memu64, memf32, memf32s, memfindvt,
  memw8, memw32, memwf32, memwf32s,
  fileread, filewrite, frametimems, fps,
  memvalid, memscan, memat, memu64at, memf32at,
  fileexists, filedelete, numlock, timems,
  seqsubst, seqpatch, seqclear, seqrules, seqapplied, scriptreplace, modmsg =
  get('log'), get('handle'), get('ownerfor'), get('enter'), get('leave'),
  get('cppclear'), get('cppfaulted'),
  get('astats'), get('arecent'), get('adrain'), get('aconfig'), get('ahash'),
  get('interest'), get('ownerneed'),
  get('gamestate'), get('gamedrain'), get('provnext'), get('provreply'), get('provlang'),
  get('keydown'), get('logflush'),
  get('membase'), get('memptr'), get('memadd'), get('memdiff'),
  get('meminmodule'),
  get('memu8'), get('memu32'), get('memu64'), get('memf32'), get('memf32s'),
  get('memfindvt'),
  get('memw8'), get('memw32'), get('memwf32'), get('memwf32s'),
  get('fileread'), get('filewrite'), get('frametimems'), get('fps'),
  get('memvalid'), get('memscan'), get('memat'), get('memu64at'),
  get('memf32at'),
  get('fileexists'), get('filedelete'), get('numlock'), get('timems'),
  get('seqsubst'), get('seqpatch'), get('seqclear'), get('seqrules'),
  get('seqapplied'), get('scriptreplace'), get('modmsg')
local navpath, navpoint, navavailable, dbh_version =
  get('navpath'), get('navpoint'), get('navavailable'), get('version')
DBH = DBH or {}
local tickcache, tickcommit = api(0), api(-1)
local tick_key, tick_fn = tickcache()
if tick_key and tick_fn then
  DBH[tick_key] = tick_fn
  tickcommit()
end
DBH.Log = log
DBH.LogFlush = logflush
DBH._keydown = keydown
DBH.Handle = handle
DBH.OwnerFor = ownerfor
-- --- DBH.Mem (read-only; native half above) -------------------------------
-- Addresses are lightuserdata, never numbers: the engine's lua_Number is a
-- 4-byte float, so a 64-bit pointer would lose bits. Use Add(ptr, off) to
-- walk structures and ReadU64 for anything that must compare exactly.
DBH.Mem = DBH.Mem or {}
local M = DBH.Mem
M.Base, M.Ptr, M.Add, M.Diff, M.InModule =
  membase, memptr, memadd, memdiff, meminmodule
M.ReadU8, M.ReadU32, M.ReadU64 = memu8, memu32, memu64
M.ReadF32, M.ReadF32s = memf32, memf32s
-- FindVtable(addr, max[, hint, radius]): objects whose first qword is addr.
-- Pass Base()+rva or a plain rva (below the module base, so unambiguous).
M.FindVtable = memfindvt
-- Writes. Only reachable through a validated pointer: every call re-checks
-- that the range is mapped before copying, so a stale object fails instead
-- of corrupting whatever took its place.
M.WriteU8, M.WriteU32, M.WriteF32 = memw8, memw32, memwf32
M.WriteF32s = memwf32s
-- Valid(ptr[, len]): is this range still mapped? Discovery code that walks a
-- chain of engine pointers needs this far more often than it needs a read.
-- At(rva): Base() + rva for module data named by RVA.
-- ReadU64At/ReadF32At: a read with an offset, so a structure walk is one call
-- per field instead of Add() followed by Read*().
-- ScanQword(start, len, value[, step]): first hit inside a range the mod
-- sizes itself, for finding an object without scanning the whole heap.
M.Valid, M.At = memvalid, memat
M.ReadU64At, M.ReadF32At = memu64at, memf32at
M.ScanQword = memscan
-- WriteMat4(ptr, t): the 16 floats of t[1..16] in one write, for the per-frame
-- case where rebuilding the argument list through unpack is wasted work.
function M.WriteMat4(ptr, t)
  if type(t) ~= 'table' then return false end
  return memwf32s(ptr, t[1], t[2], t[3], t[4], t[5], t[6], t[7], t[8],
    t[9], t[10], t[11], t[12], t[13], t[14], t[15], t[16])
end
-- DBH.File: flat files inside <game>\mods, for player-editable configs.
DBH.File = DBH.File or {}
DBH.File.Read, DBH.File.Write = fileread, filewrite
DBH.File.Exists, DBH.File.Delete = fileexists, filedelete
-- DBH.Sequence: mod-owned SEQUENCE load-path rules. Subst() matches a byte
-- pattern in any stream; Patch() is anchored to a logical offset inside a
-- stream identified by its total size. Both verify the old bytes before
-- writing, and Clear() drops every rule the calling mod owns. Stats() is a
-- snapshot for diagnostics, not a hot path.
DBH.Sequence = DBH.Sequence or {}
local Seq = DBH.Sequence
function Seq.Subst(from, to)
  return seqsubst(DBH._loading or '', from, to)
end
function Seq.Patch(size, offset, from, to)
  return seqpatch(DBH._loading or '', size, offset, from, to)
end
function Seq.Clear()
  return seqclear(DBH._loading or '')
end
function Seq.Stats()
  return { rules = seqrules(), applied = seqapplied() }
end
-- DBH.Scripts: replace a named chunk at load time. The path is relative to
-- <game>\mods, so a folder mod keeps its .luac next to its .lua files. The
-- rule is owned by the calling mod and released when it unloads.
DBH.Scripts = DBH.Scripts or {}
function DBH.Scripts.Replace(match, path)
  return scriptreplace(DBH._loading or '', match, path)
end
-- DBH.Plugins.Send(channel, text): hand a string to native plugins, which
-- receive it as DBH_EVENT_MOD_MESSAGE with the sending mod's name. Delivery is
-- synchronous on this thread. Returns true, or false plus a reason ("no plugin
-- subscribed", a bad channel, text over 64 KiB, or a plugin fault). Channels
-- are free-form names (1..63 bytes) so unrelated plugins can share the event.
DBH.Plugins = DBH.Plugins or {}
function DBH.Plugins.Send(channel, text)
  if type(channel) ~= 'string' or channel == '' then
    return false, 'channel string required'
  end
  if type(text) ~= 'string' then return false, 'text string required' end
  return modmsg(DBH._loading or '', channel, text)
end
-- DBH.Nav: the engine's own navmesh route between two points, computed on
-- request without moving anyone (docs/hooks.md S7.5). FindPath returns a table
-- { status, length, ms, points = { {x, y, z}, ... } } or nil plus a reason.
-- status 0 is a route (two points when the line is clear); 4 is a route cut off
-- at 127 polygons; 8 / 9: start / end not on the navmesh; 10: different
-- regions; 11: no route. profile (0..4, default 2, the walking controller's)
-- selects the engine's area cost table. Available() is false when disabled
-- (nav_query=0), unresolved for this build, or switched off after a fault.
DBH.Nav = DBH.Nav or {}
DBH.Nav.Available = navavailable
local nav_errors = {
  [-1] = 'unavailable', [-2] = 'AI service not created', [-3] = 'no navmesh',
  [-4] = 'start not near the navmesh', [-5] = 'engine fault; route query now off',
  [-6] = 'busy',
}
function DBH.Nav.FindPath(sx, sy, sz, ex, ey, ez, profile)
  for i, v in ipairs({ sx, sy, sz, ex, ey, ez }) do
    if type(v) ~= 'number' then return nil, 'six numbers required' end
  end
  local status, count, length, ms = navpath(sx, sy, sz, ex, ey, ez, profile)
  if status == nil then return nil, 'unavailable' end
  if status < 0 then return nil, nav_errors[status] or ('error ' .. status) end
  local points = {}
  for i = 1, count or 0 do
    local x, y, z = navpoint(i)
    if x == nil then break end
    points[i] = { x, y, z }
  end
  return { status = status, length = length, ms = ms, points = points }
end
-- DBH.Perf: read-only timing for the frame being dispatched. OnFrame runs
-- before the engine's camera/actor update, so a mod can scale movement by
-- GetFrameTimeMs()/1000 and stay frame-rate independent. GetTimeMs() is the
-- monotonic clock for everything that is expressed in seconds rather than
-- frames (poll intervals, throttled logs, timed sequences).
DBH.Perf = DBH.Perf or {}
DBH.Perf.GetFrameTimeMs = frametimems
DBH.Perf.GetFps = fps
DBH.Perf.GetTimeMs = timems
-- LogRate(key, ms, fmt, ...): log at most once per interval, keyed by a
-- string so several call sites can throttle independently. Worth its lines
-- because `frame % 120` means a different interval at every frame rate.
local rate_last = {}
function DBH.LogRate(key, ms, fmt, ...)
  if type(key) ~= 'string' or type(ms) ~= 'number' then return false end
  local now = timems()
  local last = rate_last[key]
  if last ~= nil and (now - last) < ms then return false end
  rate_last[key] = now
  if select('#', ...) > 0 then
    log(string.format(tostring(fmt), ...))
  else
    log(tostring(fmt))
  end
  return true
end
-- DBH.Config: player-editable `key = value` files in mods\. Load() keeps the
-- caller's defaults, coerces each value to the default's type (number,
-- boolean, string) and drops unknown keys, so a typo cannot silently change
-- behaviour. A missing file is created from the defaults with the caller's
-- header comment, which is what makes a config self-documenting.
DBH.Config = DBH.Config or {}
local Cfg = DBH.Config
local function cfg_trim(s) return (s:gsub('^%s+', ''):gsub('%s+$', '')) end
local function cfg_sort(t)
  local keys = {}
  for k in pairs(t) do keys[#keys + 1] = k end
  table.sort(keys)
  return keys
end
function Cfg.Template(t)
  local keys = cfg_sort(t)
  local out = {}
  for i = 1, #keys do
    local k, v = keys[i], t[keys[i]]
    if type(v) == 'boolean' then v = v and 'yes' or 'no' end
    out[#out + 1] = k .. ' = ' .. tostring(v)
  end
  return table.concat(out, '\n') .. '\n'
end
function Cfg.Load(name, defaults, header)
  local cfg, types = {}, {}
  for k, v in pairs(defaults or {}) do
    cfg[k] = v
    types[k] = type(v)
  end
  local text = fileread(name)
  if text == nil then
    local head = header or ('# ' .. tostring(name) .. '\n')
    if head:sub(-1) ~= '\n' then head = head .. '\n' end
    filewrite(name, head .. Cfg.Template(cfg))
    log('DBH.Config: ' .. tostring(name) .. ' missing, wrote defaults')
    return cfg, false, 0, 0
  end
  local seen, used = 0, 0
  for line in text:gmatch('[^\r\n]+') do
    local k, v = line:match('^%s*([%w_]+)%s*=%s*([^#]*)')
    if k then
      k = k:lower()
      v = cfg_trim(v)
      seen = seen + 1
      local t = types[k]
      if t == 'number' then
        local n = tonumber(v)
        if n ~= nil then cfg[k] = n used = used + 1 end
      elseif t == 'boolean' then
        local b = v:lower()
        cfg[k] = (b == 'yes' or b == 'true' or b == '1' or b == 'on')
        used = used + 1
      elseif t == 'string' and v ~= '' then
        cfg[k] = v
        used = used + 1
      end
    end
  end
  return cfg, true, used, seen
end
function Cfg.Save(name, t, header)
  local head = header and (header .. '\n') or ''
  return filewrite(name, head .. Cfg.Template(t))
end
DBH._owner_need = ownerneed
DBH._enter_mod = enter
DBH._leave_mod = leave
DBH._cpp_clear = cppclear
DBH._cpp_faulted = cppfaulted
DBH.version = dbh_version
DBH._mods = DBH._mods or {}
DBH._owners = DBH._owners or {}
DBH._loading = nil
-- --- DBH.Input ------------------------------------------------------------
-- Poll-only keyboard/mouse state, read with GetAsyncKeyState on the Lua
-- thread. Names are mapped here so the C side accepts a virtual-key number.
-- Press/release edges are sampled once per frame, so several mods can ask
-- about the same key without consuming each other's edge.
DBH.Input = DBH.Input or {}
local I = DBH.Input
local input_vk = {
  ['BACKSPACE']=0x08, ['TAB']=0x09, ['ENTER']=0x0D, ['RETURN']=0x0D,
  ['SHIFT']=0x10, ['CTRL']=0x11, ['CONTROL']=0x11, ['ALT']=0x12,
  ['PAUSE']=0x13, ['CAPSLOCK']=0x14, ['ESC']=0x1B, ['ESCAPE']=0x1B,
  ['SPACE']=0x20, ['PAGEUP']=0x21, ['PAGEDOWN']=0x22, ['END']=0x23,
  ['HOME']=0x24, ['LEFT']=0x25, ['UP']=0x26, ['RIGHT']=0x27,
  ['DOWN']=0x28, ['INSERT']=0x2D, ['DELETE']=0x2E,
  ['LSHIFT']=0xA0, ['RSHIFT']=0xA1, ['LCTRL']=0xA2, ['RCTRL']=0xA3,
  ['LALT']=0xA4, ['RALT']=0xA5, ['MOUSE1']=0x01, ['MOUSE2']=0x02,
  ['MOUSE3']=0x04, ['MOUSE4']=0x05, ['MOUSE5']=0x06,
}
for i = 1, 12 do input_vk['F' .. i] = 0x6F + i end
for i = 0, 9 do input_vk['NUMPAD' .. i] = 0x60 + i end
local function input_vk_of(name)
  if type(name) == 'number' then return name end
  if type(name) ~= 'string' then return nil end
  local u = name:upper()
  if input_vk[u] then return input_vk[u] end
  if #u == 1 then
    local b = u:byte()
    if (b >= 48 and b <= 57) or (b >= 65 and b <= 90) then return b end
  end
  return tonumber(u)
end
function I.IsKeyDown(name)
  local v = input_vk_of(name)
  if not v then return false end
  return keydown(v) == true
end
local input_prev, input_cur, input_edge_frame = {}, {}, nil
local function input_edge(v)
  local f = DBH._frame or -1
  if input_edge_frame ~= f then
    input_prev = input_cur
    input_cur = {}
    input_edge_frame = f
  end
  if input_cur[v] == nil then input_cur[v] = keydown(v) == true end
  return input_cur[v], input_prev[v] == true
end
function I.WasPressed(name)
  local v = input_vk_of(name)
  if not v then return false end
  local cur, prev = input_edge(v)
  return cur and not prev
end
function I.WasReleased(name)
  local v = input_vk_of(name)
  if not v then return false end
  local cur, prev = input_edge(v)
  return (not cur) and prev
end
-- With NumLock ON, Windows reports the numeric keypad as the navigation
-- cluster while Shift is held, so NUMPAD8 and UP are the same physical key.
-- Twin() names the other half; Held() accepts either. A mod that binds both
-- halves to different actions keeps that policy itself - use Twin() and
-- ignore the twin when it already belongs to another bind.
local input_twin = {
  NUMPAD8 = 'UP', UP = 'NUMPAD8', NUMPAD2 = 'DOWN', DOWN = 'NUMPAD2',
  NUMPAD4 = 'LEFT', LEFT = 'NUMPAD4', NUMPAD6 = 'RIGHT', RIGHT = 'NUMPAD6',
  NUMPAD9 = 'PAGEUP', PAGEUP = 'NUMPAD9', NUMPAD3 = 'PAGEDOWN',
  PAGEDOWN = 'NUMPAD3', NUMPAD7 = 'HOME', HOME = 'NUMPAD7',
  NUMPAD1 = 'END', END = 'NUMPAD1',
}
function I.NumLock() return numlock() == true end
function I.Twin(name)
  if type(name) ~= 'string' then return nil end
  return input_twin[name:upper()]
end
function I.Held(name)
  if I.IsKeyDown(name) then return true end
  local alt = I.Twin(name)
  if alt ~= nil then return I.IsKeyDown(alt) end
  return false
end
-- --- DBH.Audio -----------------------------------------------------------
-- C returns newline/tab separated text because the version DB carries no
-- lua_createtable/setfield; parsing here keeps the ABI to pushlstring only.
-- OnPost subscribers are grouped per mod (DBH._loading), so a reload drops
-- just that mod's callbacks.
DBH.Audio = DBH.Audio or {}
local A = DBH.Audio
A._subs = A._subs or {}
local function text(f, ...)
  local s = f(...)
  if type(s) ~= 'string' then return '' end
  return s
end
local function parse_kv(s)
  local t = {}
  for line in s:gmatch('[^\n]+') do
    local k, v = line:match('^([^=]+)=(.*)$')
    if k then t[k] = v end
  end
  return t
end
local function parse_posts(s)
  local out = {}
  for line in s:gmatch('[^\n]+') do
    local h, id, fr, b, name = line:match('^([^\t]+)\t([^\t]*)\t([^\t]*)\t([^\t]*)\t(.*)$')
    if h then
      out[#out + 1] = { hash = '0x' .. h, id = tonumber(id) or 0,
        frame = tonumber(fr) or 0, blocked = (b == '1'),
        name = (name ~= '' and name or nil) }
    end
  end
  return out
end
function A.GetStats()
  local t = parse_kv(text(astats))
  local keys = { 'available', 'enabled', 'native_filter', 'script_filter', 'muted',
    'custom_count', 'posts', 'native_drops', 'script_drops',
    'lookup_misses', 'drain_lost' }
  for i = 1, #keys do t[keys[i]] = tonumber(t[keys[i]]) or 0 end
  t.policy = t.policy or 'custom'
  return t
end
function A.IsAvailable() return A.GetStats().available == 1 end
function A.IsMusicMuted() return A.GetStats().muted == 1 end
function A.HashName(name)
  if type(name) ~= 'string' or name == '' then return nil, 'name required' end
  local h = text(ahash, name)
  if h == '' then return nil, 'hash unavailable' end
  return h
end
local function cfg(cmd, value)
  local r = text(aconfig, cmd, value, DBH._loading or '')
  if r == 'ok' then return true end
  if r:sub(1, 3) == 'ok ' then return r:sub(4) end
  if r:sub(1, 6) == 'error ' then return false, r:sub(7) end
  return false, r
end
function A.SetScriptFilter(v)
  local ok, e = cfg('set_script', v and '1' or '0')
  return ok == true, e
end
function A.SetNativeFilter(v)
  local ok, e = cfg('set_native', v and '1' or '0')
  return ok == true, e
end
function A.SetNativePolicy(p)
  if type(p) ~= 'string' then return false, 'policy must be a string' end
  local ok, e = cfg('set_policy', p)
  return ok == true, e
end
function A.SetMusicMuted(v)
  local ok, e = cfg('set_muted', v and '1' or '0')
  return ok == true, e
end
function A.AddBlockedEvent(v)
  if type(v) ~= 'string' or v == '' then return nil, 'event name or hash string required' end
  local r = text(aconfig, 'add', v, DBH._loading or '')
  if r:sub(1, 3) == 'ok ' then return r:sub(4) end
  if r:sub(1, 6) == 'error ' then return nil, r:sub(7) end
  return nil, r
end
function A.RemoveBlockedEvent(v)
  if type(v) ~= 'string' or v == '' then return false, 'event name or hash string required' end
  local r = text(aconfig, 'remove', v, DBH._loading or '')
  if r:sub(1, 3) == 'ok ' then return true end
  if r:sub(1, 6) == 'error ' then return false, r:sub(7) end
  return false, r
end
function A.ClearBlockedEvents()
  local r = text(aconfig, 'clear', '', DBH._loading or '')
  if r == 'ok' then return true end
  if r:sub(1, 6) == 'error ' then return false, r:sub(7) end
  return false, r
end
function A.GetRecentPosts(n)
  return parse_posts(text(arecent, tostring(tonumber(n) or 16)))
end
function A._drain(cap)
  return parse_posts(text(adrain, tostring(cap or 32)))
end
function A.OnPost(fn)
  if type(fn) ~= 'function' then return nil end
  local name = DBH._loading
  if type(name) ~= 'string' then name = '<anonymous>' end
  local m = A._subs[name]
  if not m then m = {} A._subs[name] = m end
  m[#m + 1] = fn
  interest()
  return #m
end
-- Callbacks are grouped per mod name. DBH._loading is the mod whose chunk
-- is running right now, so a reload can drop just that mod's callbacks
-- (DBH._mods[name] = nil) and re-register them without touching the rest.
function DBH.OnFrame(fn)
  if type(fn) ~= 'function' then return nil end
  local name = DBH._loading
  if type(name) ~= 'string' then name = '<anonymous>' end
  local m = DBH._mods[name]
  if not m then m = {} DBH._mods[name] = m end
  m[#m + 1] = fn
  interest()
  return #m
end
-- DBH.OnUnload(fn): run when this mod is replaced, reloaded or removed. A mod
-- that patches engine memory cannot rely on its own top-level code running
-- again - a reload drops the chunk and everything it defined - so the undo
-- has to be registered somewhere the loader owns. Callbacks run in the mod
-- environment with the usual CppCall fault recovery, and a failure is
-- reported instead of aborting the rest.
DBH._unload = DBH._unload or {}
function DBH.OnUnload(fn)
  if type(fn) ~= 'function' then return nil end
  local name = DBH._loading
  if type(name) ~= 'string' then name = '<anonymous>' end
  local m = DBH._unload[name]
  if not m then m = {} DBH._unload[name] = m end
  m[#m + 1] = fn
  return #m
end
-- Reading. The engine records which object owns each variable when the game
-- itself reads or writes it; DBH._owners (republished from C++ every few
-- seconds) says which service and owner that was, and both the service and
-- the owner are handed back as handles the engine will accept.
--
-- An owner is only in that table while the engine is still using the object
-- behind it: a scene change frees the old objects, and passing a freed owner
-- to the engine faults it (docs/history/phase3-journal.md S21). So a name
-- stops resolving when the game stops touching it, and starts again when the
-- game touches it again.
local GETTERS = { 'GetVariableInt', 'GetVariableBool', 'GetVariableFloat', 'GetVariableString' }
local function getter_for(m)
  if type(m) ~= 'string' then return nil end
  local g = m:gsub('^Set', 'Get'):gsub('^Add', 'Get')
  if g:match('^GetVariable') then return g end
  return nil
end
function DBH.OwnerOf(name)
  ownerneed()
  if type(name) ~= 'string' then return nil end
  for svcHex, vars in pairs(DBH._owners or {}) do
    local e = vars[name]
    if e then return svcHex, e.owner, e.method, e.hits end
  end
  return nil
end
function DBH.GetVariable(name)
  ownerneed()
  if type(name) ~= 'string' then return nil, 'name must be a string' end
  for svcHex, vars in pairs(DBH._owners or {}) do
    local e = vars[name]
    if e then
      local svc = DBH.Handle(svcHex)
      local owner = DBH.OwnerFor(svcHex, name)
      if svc and owner then
        local order = {}
        local first = getter_for(e.method)
        if first then order[#order + 1] = first end
        for i = 1, #GETTERS do order[#order + 1] = GETTERS[i] end
        for i = 1, #order do
          local ok, v = pcall(CppCall, svc, order[i], name, owner)
          if ok and v ~= nil then return v, svcHex, order[i] end
        end
      end
    end
  end
  return nil, 'unknown variable (no live observed owner)'
end
function DBH.HasVariable(name)
  ownerneed()
  local svcHex = DBH.OwnerOf(name)
  if not svcHex then return false end
  local svc, owner = DBH.Handle(svcHex), DBH.OwnerFor(svcHex, name)
  if not svc or not owner then return false end
  local ok, v = pcall(CppCall, svc, 'HasVariable', name, owner)
  return (ok and v) and true or false
end
-- Writing. Same observed owner and the arity the census saw the game use
-- ((str,num,lud) / (str,bool,lud) / (str,str,lud)); the setter is chosen
-- from the Lua value's type.
function DBH.SetVariable(name, value)
  ownerneed()
  local svcHex = DBH.OwnerOf(name)
  if not svcHex then return false, 'unknown variable (no live observed owner)' end
  local svc, owner = DBH.Handle(svcHex), DBH.OwnerFor(svcHex, name)
  if not svc or not owner then return false, 'no handle' end
  local t, m = type(value), nil
  if t == 'boolean' then m = 'SetVariableBool'
  elseif t == 'number' then
    if value == math.floor(value) then m = 'SetVariableInt'
    else m = 'SetVariableFloat' end
  elseif t == 'string' then m = 'SetVariableString'
  else return false, 'unsupported value type: ' .. t end
  local ok, e = pcall(CppCall, svc, m, name, value, owner)
  if ok then return true, m end
  return false, tostring(e)
end
-- The owner-less global store (GS_GLOBAL_VARIABLES) takes just the name, and
-- only has a value once the game has added it. Its service handle is resolved
-- from the engine's own class registry (QDScript) at call time - never a
-- hardcoded absolute address, which would silently return nil for every
-- global if the image ever relocated.
function DBH.GlobalVariable(name)
  local cls = QDScript and QDScript.GS_GLOBAL_VARIABLES
  local svc = cls and cls['']
  if not svc then return nil end
  local ok, v = pcall(CppCall, svc, 'GetVariableInt', name)
  if ok and v ~= nil then return v end
  return nil
end
-- Writing the owner-less global store. The static census confirms only
-- SetVariableInt and SetVariableBool on this service: there is no float or
-- string setter, so reject those instead of silently coercing. The readback
-- is the caller's job because the store has no typed getter, and some
-- globals may be write-only.
function DBH.SetGlobalVariable(name, value)
  if type(name) ~= 'string' then return false, 'name must be a string' end
  local cls = QDScript and QDScript.GS_GLOBAL_VARIABLES
  local svc = cls and cls['']
  if not svc then return false, 'global store unavailable' end
  local t, m = type(value), nil
  if t == 'boolean' then m = 'SetVariableBool'
  elseif t == 'number' then
    if value ~= value or value == math.huge or value == -math.huge then
      return false, 'unsupported value: ' .. tostring(value)
    end
    if value == math.floor(value) then m = 'SetVariableInt'
    else return false, 'global store has no float setter' end
  else return false, 'unsupported value type: ' .. t end
  local ok, e = pcall(CppCall, svc, m, name, value)
  if ok then return true, m end
  return false, tostring(e)
end
-- --- DBH.Game ------------------------------------------------------------
-- Read-only lifecycle state plus GUID-keyed variable access. Lifecycle
-- events are queued by the CppCall detour (hook bit 32); chapter/checkpoint
-- identity comes from the engine's own strings: the storyboard's live scene
-- label and the save path ("Game/Chapters/...", "Game/Checkpoints/...").
DBH.Game = DBH.Game or {}
local G = DBH.Game
G._subs = G._subs or {}
-- Parsed once per engine frame: every Flow accessor used to re-parse the whole
-- native snapshot, which is a string push plus a gmatch over ten lines. Mods
-- poll this at 4 Hz or faster, so the cache is the difference between one parse
-- per frame and several. The native state only changes between ticks (the
-- CppCall detour runs on the same thread), so a frame is a safe key.
local gs_cache, gs_frame = nil, nil
local function game_state()
  local f = DBH._frame
  if f ~= nil and gs_cache ~= nil and gs_frame == f then return gs_cache end
  local t = parse_kv(text(gamestate))
  t.chapter = (t.chapter ~= '' and t.chapter or nil)
  t.checkpoint = (t.checkpoint ~= '' and t.checkpoint or nil)
  t.scene = (t.scene ~= '' and t.scene or nil)
  t.scene_active = t.scene_active == '1'
  t.scan = t.scan == '1'
  t.paused = t.paused == '1'
  t.subscene = tonumber(t.subscene) or 0
  t.frame = tonumber(t.frame) or 0
  t.generation = tonumber(t.generation) or 0
  if f ~= nil then gs_cache, gs_frame = t, f end
  return t
end

-- --- DBH.Game.Flow -------------------------------------------------------
-- Chapter/scene/checkpoint identity. `scene` is the live label the storyboard
-- published ("0301C Police Works"), observed by the CppCall detour, so reading
-- it is a cached lookup rather than a CppCall. `chapter` is the chapter of the
-- last save path and can lag by a whole chapter; it is only a fallback.
G.Flow = G.Flow or {}
local F = G.Flow
function F.GetState()
  -- A fresh table per call: mods may treat the result as their own, and the
  -- internal cache must not be mutated through it.
  local t = game_state()
  local c = {}
  for k, v in pairs(t) do c[k] = v end
  return c
end
-- Live scene label; nil before the storyboard publishes one (boot, transitions).
function F.GetSceneName() return game_state().scene end
function F.GetChapterId()
  local s = game_state()
  return s.scene or s.chapter
end
function F.GetCheckpoint() return game_state().checkpoint end
function F.IsSceneActive() return game_state().scene_active end
function F.OnEvent(fn) return G.OnEvent(fn) end
-- Shortcut for DBH.Game.Flow.
DBH.Flow = F

-- Compatibility: the same accessors stay on DBH.Game.
function G.GetState() return F.GetState() end
function G.GetChapterId() return F.GetChapterId() end
function G.GetCheckpoint() return F.GetCheckpoint() end
function G.GetSceneName() return F.GetSceneName() end
function G.IsSceneActive() return F.IsSceneActive() end
function G.IsScanMode() return game_state().scan end
function G.IsPaused() return game_state().paused end
local EMPTY_EVENTS = {}
function G._drain(cap)
  local s = text(gamedrain, tostring(cap or 32))
  -- No events is the common case: return one shared table instead of allocating
  -- a fresh (empty) one every tick for every subscribed mod.
  if s == '' then return EMPTY_EVENTS end
  local out = {}
  for line in s:gmatch('[^\n]+') do
    local ty, fr, a, b = line:match('^([^\t]*)\t([^\t]*)\t([^\t]*)\t(.*)$')
    if ty then
      out[#out + 1] = { type = ty, frame = tonumber(fr) or 0,
        arg = (a ~= '' and a or nil), arg2 = (b ~= '' and b or nil) }
    end
  end
  return out
end
function G.OnEvent(fn)
  if type(fn) ~= 'function' then return nil end
  local name = DBH._loading
  if type(name) ~= 'string' then name = '<anonymous>' end
  local m = G._subs[name]
  if not m then m = {} G._subs[name] = m end
  m[#m + 1] = fn
  interest()
  return #m
end
-- --- DBH.Game.Vars -------------------------------------------------------
-- GUID-keyed access to GC_VARIABLE_CONTAINER, the service the game scripts
-- use for relationship scores. The GUIDs and holder-object names are
-- identifiers copied from the shipped relation/deviance scripts; no script
-- bodies are shipped. The container is resolved at call time because the
-- QDScript.GO_* globals do not exist yet when mods load.
G.Vars = G.Vars or {}
local V = G.Vars
V.Entries = V.Entries or {
  ['connor_hank'] = { score='173686f9-8215-45ac-8300-3e9881b1e0f9',
    threshold='190aa841-1a3c-4462-b0b2-73c9d554c817',
    tier='c5624f11-7b95-4d77-ab5a-2bdf7607801a',
    flag='f1469e5d-bc54-42db-8d8f-0cef322d98f1', holder='GO_c368f8ca69bd9565' },
  ['connor_amanda'] = { score='33d02dc6-63e1-4df5-a43c-e3d953e01aef',
    threshold='50cc4957-876e-44c1-80a7-c3e02a80f273',
    tier='3178722d-d49c-46fc-aec5-7ebb7d38e299',
    flag='cf4c1412-efc6-4b07-9046-d1d51f9eb34b', holder='GO_86de058a9b2d12c5' },
  ['connor_deviance'] = { score='07695043-4041-4776-9e8b-150918b91ce9',
    threshold='b0df1e8c-96f4-47c8-9cf0-2adb7c342382',
    tier='2600c217-6bc3-4388-b36a-1f6bedda2d2c',
    flag='60ff2629-522e-426c-9cbc-829a0263fbab', holder='GO_c44205f6fd2c91af' },
  ['kara_alice'] = { score='87ecdb48-f64b-4f18-a90a-9e6d97e33fce',
    threshold='fb8c83b8-2652-4bd7-ae6b-39f7552b68a5',
    tier='569db1e3-ff95-4dd7-96df-6ea012ebd8bb',
    flag='c7083f8c-5347-4ea2-aab6-fc6a837bc4cd', holder='GO_155349ad80e9b79f' },
  ['kara_luther'] = { score='8633732f-b728-423f-8366-d963d14aa284',
    threshold='ce006906-f55a-4dd7-8d42-f4a37c4bbc26',
    tier='6bc940b5-71bc-4756-906b-0a048cd6cccc',
    flag='35466112-2b56-4e0a-9bf3-1b8ef9620cb6', holder='GO_33accccf113d52ff' },
  ['markus_josh'] = { score='838c1ed9-a75c-46b0-a735-120a9ca4ca92',
    threshold='c83ddc6f-b42c-4f32-b212-744f6fec8c39',
    tier='236c730d-aa87-4101-b7f0-1964aca5ca78',
    flag='afea1040-3097-4ca6-b63b-8e5237104e8b', holder='GO_b6f235d10252856a' },
  ['markus_north'] = { score='0a361a3d-4cfb-4cbd-abb1-950d8d724b0e',
    threshold='4b6a812f-9dee-42b6-ba0b-74ce1f3d89d6',
    tier='e15bdb40-b70b-4ffd-8453-0060f08e8fc3',
    flag='c572baf6-b289-41fd-8ff2-9ec3450f626b', holder='GO_c342b3f33affdfd5' },
  ['markus_simon'] = { score='eb49d44e-43ef-46be-a2e8-accff3b29528',
    threshold='441a7c90-5791-4df9-a882-f5361e99f4fb',
    tier='13b678b7-8fe5-4942-b444-7738f6235e41',
    flag='d3172bce-906e-49c7-acd3-0b8b1011889e', holder='GO_cdf9039ae99e5882' },
}
local rel_aliases = { hank='connor_hank', amanda='connor_amanda',
  deviance='connor_deviance', alice='kara_alice', luther='kara_luther',
  josh='markus_josh', north='markus_north', simon='markus_simon' }
local score_obj = 'GO_15d77ed32e94a855'
local flag_obj = 'GO_9494ac0ff3da2456'
local function vars_svc()
  if type(QDScript) ~= 'table' then return nil end
  local c = QDScript.GC_VARIABLE_CONTAINER
  if type(c) ~= 'table' then return nil end
  return c['']
end
local function vars_obj(ref)
  if ref == nil then return nil end
  if type(ref) ~= 'string' then return ref end
  if type(QDScript) ~= 'table' then return nil end
  local go = QDScript[ref]
  if type(go) ~= 'table' then return nil end
  return go['']
end
local function vars_ready()
-- Engine CppCall is not safe while mods are still loading: the bridge is
-- bootstrapping inside the CppCall detour, and a mod top-level chunk that
-- calls CppCall there wedges the Lua thread (observed live: the log stops
-- and the game keeps rendering but never ticks). Fail cleanly instead.
  if DBH._booting then
    if not DBH._boot_warn then
      DBH._boot_warn = true
      DBH.Log('DBH.Game.Vars: not available during mod load; call it from ' ..
        'DBH.OnFrame/DBH.Game.OnEvent instead')
    end
    return false
  end
  return true
end
local function vars_get(guid, obj, method)
  if not vars_ready() then return nil end
  local svc = vars_svc()
  if not svc or type(guid) ~= 'string' then return nil end
  local o = vars_obj(obj)
  if o == nil then return nil end
  local ok, v = pcall(CppCall, svc, method, guid, o)
  if ok then return v end
  return nil
end
-- Setters take (guid, value, obj) while getters take (guid, obj); the
-- engine's own scripts are the reference for that asymmetry.
local function vars_set(guid, obj, method, value)
  if not vars_ready() then return false, 'not available during mod load' end
  local svc = vars_svc()
  if not svc then return false, 'variable container unavailable' end
  if type(guid) ~= 'string' then return false, 'guid must be a string' end
  local o = vars_obj(obj)
  if o == nil then return false, 'holder object unavailable' end
  local ok, e = pcall(CppCall, svc, method, guid, value, o)
  if ok then return true end
  return false, tostring(e)
end
function V.GetFloat(guid, obj) return vars_get(guid, obj, 'GetVariableFloat') end
function V.GetInt(guid, obj) return vars_get(guid, obj, 'GetVariableInt') end
function V.GetBool(guid, obj) return vars_get(guid, obj, 'GetVariableBool') end
function V.GetString(guid, obj) return vars_get(guid, obj, 'GetVariableString') end
function V.SetFloat(guid, obj, value)
  if type(value) ~= 'number' then return false, 'value must be a number' end
  return vars_set(guid, obj, 'SetVariableFloat', value)
end
function V.SetInt(guid, obj, value)
  if type(value) ~= 'number' then return false, 'value must be a number' end
  return vars_set(guid, obj, 'SetVariableInt', math.floor(value))
end
function V.SetBool(guid, obj, value)
  if type(value) ~= 'boolean' then return false, 'value must be a boolean' end
  return vars_set(guid, obj, 'SetVariableBool', value)
end
function V.SetString(guid, obj, value)
  if type(value) ~= 'string' then return false, 'value must be a string' end
  return vars_set(guid, obj, 'SetVariableString', value)
end
-- Untyped convenience: typed getters are unambiguous; Get tries each type in
-- turn. A number is written as Int when it is integral, so use SetFloat for
-- relationship scores.
function V.Get(guid, obj)
  local v = V.GetFloat(guid, obj)
  if v ~= nil then return v end
  v = V.GetInt(guid, obj)
  if v ~= nil then return v end
  v = V.GetBool(guid, obj)
  if v ~= nil then return v end
  return V.GetString(guid, obj)
end
function V.Set(guid, obj, value)
  local t = type(value)
  if t == 'boolean' then return V.SetBool(guid, obj, value) end
  if t == 'string' then return V.SetString(guid, obj, value) end
  if t ~= 'number' then return false, 'unsupported value type: ' .. t end
  if value ~= value or value == math.huge or value == -math.huge then
    return false, 'value must be finite'
  end
  if value == math.floor(value) then return V.SetInt(guid, obj, value) end
  return V.SetFloat(guid, obj, value)
end
local function rel_entry(id)
  if type(id) ~= 'string' then return nil end
  return V.Entries[rel_aliases[id] or id]
end
function V.RelationIds()
  local out = {}
  for id in pairs(V.Entries) do out[#out + 1] = id end
  table.sort(out)
  return out
end
function V.GetEntry(id)
  local e = rel_entry(id)
  if not e then return nil end
  local t = {}
  for k, v in pairs(e) do t[k] = v end
  t.id = rel_aliases[id] or id
  return t
end
function V.GetRelation(id)
  local e = rel_entry(id)
  if not e then return nil end
  return V.GetFloat(e.score, score_obj)
end
function V.SetRelation(id, value)
  local e = rel_entry(id)
  if not e then return false, 'unknown relation' end
  if type(value) ~= 'number' then return false, 'value must be a number' end
  local ok, err = V.SetFloat(e.score, score_obj, value)
  if not ok then return false, err end
-- The engine keeps the previous score in the threshold variable for its UI
-- delta; mirror that so the next script read sees a consistent pair.
  V.SetFloat(e.threshold, e.holder, value)
  return true
end
function V.AddRelation(id, delta)
  local cur = V.GetRelation(id)
  if cur == nil then return false, 'relation unavailable' end
  return V.SetRelation(id, cur + (tonumber(delta) or 0))
end
function V.GetRelationInfo(id)
  local e = rel_entry(id)
  if not e then return nil end
  return { id = rel_aliases[id] or id,
    score = V.GetFloat(e.score, score_obj),
    threshold = V.GetFloat(e.threshold, e.holder),
    tier = V.GetInt(e.tier, e.holder),
    flag = V.GetBool(e.flag, flag_obj) }
end
-- --- DBH.Game.Camera -------------------------------------------------------
-- Two distinct objects share the options variable container:
--   * viewport/options root (nType 4003) - the Viewport* methods;
--   * camera director (nType 4204)      - the behavior/switch methods,
--     reached through the shipped `opts:GetCameraDirector(1)` call.
-- The director accessor null-checks its viewport lookup; the Viewport*
-- methods do not (a missing viewport faults at +0x1F0 or +0x520). So every
-- viewport call is gated on a successful director resolve.
G.Camera = G.Camera or {}
local C = G.Camera
local CAM_VIEW_GUID = '3980c151-6b07-4f42-b70e-70c1e167a021'
local function cam_svc()
  if type(QDScript) ~= 'table' then return nil end
  local c = QDScript.GC_VARIABLE_CONTAINER
  if type(c) ~= 'table' then return nil end
  return c['']
end
local function cam_root()
  if type(QDScript) ~= 'table' then return nil end
  local t = QDScript.GO_4d4a19cbbd3d106e
  if type(t) ~= 'table' then return nil end
  return t['']
end
local function cam_boot_guard()
  if DBH._booting then
    if not DBH._boot_warn then
      DBH._boot_warn = true
      DBH.Log('DBH.Game.Camera: not available during mod load; call it from ' ..
        'DBH.OnFrame/DBH.Game.OnEvent instead')
    end
    return false
  end
  return true
end
local function cam_view()
  local svc, root = cam_svc(), cam_root()
  if not svc or not root then return nil end
  local ok, ci = pcall(CppCall, svc, 'GetVariableComInstance', CAM_VIEW_GUID, root)
  if not ok then return nil end
  return ci
end
local function cam_method(ci, name)
  if not ci then return nil end
  local mt = getmetatable(ci)
  if type(mt) ~= 'table' then return nil end
  local fn = mt[name]
  if type(fn) ~= 'function' then return nil end
  return fn
end
local function cam_info(ci)
  if not ci then return nil end
  local out = {}
  local keys = { 'GetName', 'GetType', 'GetID' }
  for i = 1, #keys do
    local fn = cam_method(ci, keys[i])
    if fn then
      local ok, v = pcall(fn, ci)
      if ok then out[keys[i]] = v end
    end
  end
  return out
end
-- A valid gameplay state is an identity pair, not just two non-nil
-- userdata. GetCameraDirector(1) returns a wrapper for whatever 4003
-- component is current; on the chapter-load 'GM Display' viewport that
-- wrapper has no usable name/type/id and the Viewport* handlers fault.
local function cam_valid(view, dir, vi, di)
  if not view or not dir or not vi or not di then return false end
  if vi.GetType ~= 4003 or vi.GetID ~= -1 then return false end
  if di.GetType ~= 4204 then return false end
  if type(di.GetName) ~= 'string' or #di.GetName == 0 then return false end
  return true
end
local function cam_id(t)
  if not t then return 'nil' end
  return tostring(t.GetName) .. '/' .. tostring(t.GetType) .. '/' .. tostring(t.GetID)
end
local cam_last_sig = nil
local function cam_log_state(view, dir, valid, vi, di)
  local sig = type(view) .. ':' .. cam_id(vi) .. '|' .. type(dir) .. ':' ..
    cam_id(di) .. '|' .. tostring(valid)
  if sig == cam_last_sig then return end
  cam_last_sig = sig
  DBH.Log('DBH.Game.Camera: state view=' .. type(view) .. '/' .. cam_id(vi) ..
    ' dir=' .. type(dir) .. '/' .. cam_id(di) .. ' valid=' .. tostring(valid) ..
    ' (want view 4003/-1, dir 4204/named)')
  if DBH.LogFlush then DBH.LogFlush() end
end
-- One resolve per frame. The cache holds the validated pair and the raw
-- identities, so IsReady() and every viewport method see the same answer.
local cam_frame, cam_view_ci, cam_dir_ci = nil, nil, nil
local cam_valid_flag, cam_view_info, cam_dir_info = false, nil, nil
local function cam_state()
  local f = DBH._frame
  if f ~= nil and cam_frame == f then
    return cam_view_ci, cam_dir_ci, cam_valid_flag, cam_view_info, cam_dir_info
  end
  local view = cam_view()
  local dir = nil
  local vi, di, valid = nil, nil, false
  if view then
    local ok, d = pcall(function() return view:GetCameraDirector(1) end)
    if ok then dir = d end
    vi = cam_info(view)
    if dir then di = cam_info(dir) end
    valid = cam_valid(view, dir, vi, di)
  end
  cam_log_state(view, dir, valid, vi, di)
  if f ~= nil then
    cam_frame, cam_view_ci, cam_dir_ci = f, view, dir
    cam_valid_flag, cam_view_info, cam_dir_info = valid, vi, di
  end
  return view, dir, valid, vi, di
end
function C.IsReady()
  if not cam_boot_guard() then return false end
  local _, _, valid = cam_state()
  return valid
end
function C.GetViewportInfo()
  if not cam_boot_guard() then return nil end
  local _, _, _, vi = cam_state()
  return vi
end
function C.GetDirectorInfo()
  if not cam_boot_guard() then return nil end
  local _, _, _, _, di = cam_state()
  return di
end
-- Director methods (4204), not viewport methods.
function C.GetBehavior()
  if not cam_boot_guard() then return nil end
  local _, dir, valid = cam_state()
  if not valid then return nil end
  local fn = cam_method(dir, 'SwitchBehaviorGetIndex')
  if not fn then return nil end
  local ok, v = pcall(fn, dir)
  if ok then return v end
  return nil
end
function C.SwitchNext()
  if not cam_boot_guard() then return false end
  local _, dir, valid = cam_state()
  if not valid then return false end
  local fn = cam_method(dir, 'SwitchNextBehavior')
  if not fn then return false end
  return pcall(fn, dir)
end
function C.SwitchPrev()
  if not cam_boot_guard() then return false end
  local _, dir, valid = cam_state()
  if not valid then return false end
  local fn = cam_method(dir, 'SwitchPrevBehavior')
  if not fn then return false end
  return pcall(fn, dir)
end
-- Viewport reads/writes use index 1 (same shape as GetCameraDirector(1)).
function C.GetCamFOV()
  if not cam_boot_guard() then return nil end
  local view, _, valid = cam_state()
  if not valid then return nil end
  local fn = cam_method(view, 'ViewportGetCamFOV')
  if not fn then return nil end
  local ok, v = pcall(fn, view, 1)
  if ok then return v end
  return nil
end
function C.GetCameraPosition()
  if not cam_boot_guard() then return nil end
  local view, _, valid = cam_state()
  if not valid then return nil end
  local fn = cam_method(view, 'ViewportGetCameraPosition')
  if not fn then return nil end
  local ok, v = pcall(fn, view, 1)
  if ok then return v end
  return nil
end
function C.GetCameraBehavior()
  if not cam_boot_guard() then return nil end
  local view, _, valid = cam_state()
  if not valid then return nil end
  local fn = cam_method(view, 'ViewportGetCameraBehavior')
  if not fn then return nil end
  local ok, v = pcall(fn, view, 1)
  if ok then return v end
  return nil
end
function C.SetBehavior(index)
  if not cam_boot_guard() then return false, 'not available during mod load' end
  if type(index) ~= 'number' then return false, 'index must be number' end
  local view, _, valid = cam_state()
  if not valid then return false, 'camera not ready' end
  local fn = cam_method(view, 'ViewportSetCameraBehavior')
  if not fn then return false, 'ViewportSetCameraBehavior unavailable' end
  local ok, e = pcall(fn, view, 1, index)
  if not ok then return false, tostring(e) end
  return true
end
-- Freecam is a viewport method. It is the call that crashed the timer mod at
-- exe+0x84130d when viewport 1 was absent, so it gets the same cam_state()
-- gate. IsFreeCam() reports the last successful command; IsReady() says
-- whether that report is meaningful right now. There is deliberately no
-- automatic disable on scene transitions - the mod owns that policy.
local freecam_on = false
function C.IsFreeCam()
  return freecam_on
end
function C.SetFreeCam(enabled)
  if not cam_boot_guard() then return false, 'not available during mod load' end
  if type(enabled) ~= 'boolean' then return false, 'enabled must be boolean' end
  local view, _, valid = cam_state()
  if not valid then return false, 'camera not ready' end
  local method = enabled and 'ViewportMakeFreeCam' or 'ViewportDisableFreeCam'
  local fn = cam_method(view, method)
  if not fn then return false, method .. ' unavailable' end
  local ok, e = pcall(fn, view, 1)
  if not ok then return false, tostring(e) end
  freecam_on = enabled
  return true
end
-- Frame dispatch. Defined once here rather than rebuilt per frame: the tick
-- chunk then only has to say `DBH._tick(<frame>)`, so the loop is parsed
-- once at bootstrap instead of ~60 times a second. Every callback stays
-- isolated in its own pcall and is bracketed by _enter_mod/_leave_mod, so a
-- CppCall it issues is recognised as mod-issued (and a fault inside the
-- engine becomes a Lua error instead of a crash). A failing callback is
-- reported once per session, not once per frame.
local snap_mods, snap_audio, snap_game = {}, {}, {}
local function dbh_keys(t, out)
  local n = 0
  for k in pairs(t) do n = n + 1; out[n] = k end
  for i = n + 1, #out do out[i] = nil end
  return n
end
-- Native provider request service. DBH_Api.vars_request can be called from any
-- thread; the reads themselves must run here on the game/Lua thread through the
-- same CppCall path mods use. A failed or unavailable read is reported back as
-- status 2/3, never as a crash. Bounded per frame so a flood cannot stall it.
local function prov_drain()
  for _ = 1, 8 do
    local line = provnext()
    if not line then return end
    local id, scope, typ, name, holder = line:match(
      '^(%d+)\t(%d+)\t(%d+)\t([^\t]*)\t(.*)$')
    if not id then return end
    local status, text = 2, ''
    if not DBH._booting and name ~= '' then
      local v
      if scope == '1' then
        local cls = QDScript and QDScript.GS_GLOBAL_VARIABLES
        local svc = cls and cls['']
        if svc then
          local method = (typ == '1' and 'GetVariableFloat') or
            (typ == '2' and 'GetVariableInt') or
            (typ == '3' and 'GetVariableBool') or 'GetVariableString'
          local ok, r = pcall(CppCall, svc, method, name)
          if ok then v = r end
        end
      else
        local getter = (typ == '1' and 'GetFloat') or
          (typ == '2' and 'GetInt') or
          (typ == '3' and 'GetBool') or 'GetString'
        local fn = DBH.Game.Vars[getter]
        if fn then
          local ok, r = pcall(fn, name, holder)
          if ok then v = r end
        end
      end
      if v ~= nil then status, text = 0, tostring(v) end
    end
    provreply(id, status, text)
  end
end

-- Poll the live QDR.GameManager language getters. The demo's text-language
-- setting drives both the interface and subtitles, so gui and subtitle normally
-- match; they are still read separately because the native API exposes both.
-- The getters are cheap; 60 frames (~1 s) is enough for a menu change and keeps
-- the provider snapshot fresh without touching the engine every frame.
local function prov_language(f)
  if DBH._booting then return end
  local last = DBH._lang_frame
  if last ~= nil and f < last + 60 then return end
  DBH._lang_frame = f
  local gm = (type(QDR) == 'table') and QDR.GameManager or nil
  if not gm then
    provlang(-1, -1, -1)
    return
  end
  local ok_g, gui = pcall(function() return gm:GetIhmLanguage() end)
  local ok_a, audio = pcall(function() return gm:GetAudioLanguage() end)
  local ok_s, sub = pcall(function() return gm:GetSubtitleLanguage() end)
  if ok_g and ok_a and ok_s and type(gui) == 'number' and type(audio) == 'number' and
      type(sub) == 'number' then
    provlang(gui, audio, sub)
  else
    provlang(-1, -1, -1)
  end
end

local function prov_service(f)
  if not provnext then return end
  -- Bracket the reads like a mod callback: the CppCall detour treats them as
  -- mod-issued, so an engine fault becomes a Lua error instead of a crash. The
  -- language getters are ordinary userdata methods on QDR.GameManager, polled
  -- here because they must run on the game/Lua thread.
  DBH._enter_mod()
  local ok, e = pcall(function()
    prov_language(f)
    prov_drain()
  end)
  DBH._leave_mod()
  if not ok and not DBH._prov_warn then
    DBH._prov_warn = true
    DBH.Log('provider: request service failed (reported once): ' .. tostring(e))
  end
end

function DBH._tick(f)
  prov_service(f)
  if not DBH._mods then return end
  DBH._frame = f
  DBH._errs = DBH._errs or {}
-- Drain native audio posts before OnFrame, but only when someone subscribed:
-- the ring cursor is advanced by the drain, so an idle session pays nothing.
  if DBH.Audio and next(DBH.Audio._subs) ~= nil then
    local posts = DBH.Audio._drain(32)
    if #posts > 0 then
      local sn = dbh_keys(DBH.Audio._subs, snap_audio)
      for si = 1, sn do
        local name = snap_audio[si]
        local list = DBH.Audio._subs[name]
        if list then
          for i = 1, #list do
            DBH._enter_mod()
            local prev = DBH._loading
            DBH._loading = name
            for j = 1, #posts do
              local ok, e = pcall(list[i], posts[j])
              if not ok then
                local k = name .. '#post#' .. i
                if not DBH._errs[k] then
                  DBH._errs[k] = true
                  DBH.Log('DBH.Audio.OnPost[' .. name .. '] callback ' .. i ..
                    ' error (reported once): ' .. tostring(e))
                end
              end
            end
            DBH._loading = prev
            DBH._leave_mod()
          end
        end
      end
    end
  end
-- DBH.Game events are queued by the CppCall detour, so they are independent
-- of OnFrame subscribers. Dispatch them with the same per-mod isolation.
  if DBH.Game and next(DBH.Game._subs) ~= nil then
    local evs = DBH.Game._drain(32)
    if #evs > 0 then
      local gn = dbh_keys(DBH.Game._subs, snap_game)
      for gi = 1, gn do
        local name = snap_game[gi]
        local list = DBH.Game._subs[name]
        if list then
          for i = 1, #list do
            DBH._enter_mod()
            local prev = DBH._loading
            DBH._loading = name
            for j = 1, #evs do
              local ok, e = pcall(list[i], evs[j])
              if not ok then
                local k = name .. '#game#' .. i
                if not DBH._errs[k] then
                  DBH._errs[k] = true
                  DBH.Log('DBH.Game.OnEvent[' .. name .. '] callback ' .. i ..
                    ' error (reported once): ' .. tostring(e))
                end
              end
            end
            DBH._loading = prev
            DBH._leave_mod()
          end
        end
      end
    end
  end
  local mn = dbh_keys(DBH._mods, snap_mods)
  for mi = 1, mn do
    local name = snap_mods[mi]
    local list = DBH._mods[name]
    if list then
      for i = 1, #list do
        DBH._enter_mod()
        local prev = DBH._loading
        DBH._loading = name
        local ok, e = pcall(list[i], f)
        DBH._loading = prev
        DBH._leave_mod()
        if not ok then
          local k = name .. '#' .. i
          if not DBH._errs[k] then
            DBH._errs[k] = true
            DBH.Log('DBH.OnFrame[' .. name .. '] callback ' .. i ..
              ' error (reported once): ' .. tostring(e))
          end
        end
      end
    end
  end
end
-- Mods are loaded next, still inside this bootstrap. Keep the flag set
-- until LoadMods finishes so DBH.Game.Vars cannot issue a CppCall from a
-- mod's top-level chunk.
DBH._booting = true
return true
