-- probe_ci.lua - enumerate the GetCI / COM-controller interface surface.
--
-- Read-only probe. Everything it learns goes to DBHook.log with the "CI:"
-- prefix. Grep for that prefix, not the whole log.
--
-- v2 additions:
--   * every controller observation carries the Lua controller table's
--     _com_type / _prototypeName / _ciName, so a metatable can be joined to
--     the static class registry (FUN_140588fb0, 486 classes)
--   * first sight of a metatable calls GetType/GetName/GetID and reads the
--     mt's _nType value; class IDs are formatted through a known-name table
--   * all metatable keys are dumped (not just the first 80), with the C/Lua
--     closure address appended for method entries
--   * userdata payload at +0x28 is followed to its first qword, and both are
--     checked with DBH.Mem.InModule to confirm the COM instance / vtable
--   * runtime __index lookups are attributed to a type number
--   * larger object budget, priority GetCI sweep, periodic heartbeat
--
-- v3 fixes:
--   * the userdata header (ud/payload/vtable) is read once per type, after
--     GetType materializes the COM instance. v2 read it for every distinct
--     userdata (12,701 times) and burned most of the 40k line budget.
--   * _nType is the primary class id; GetType confirms it and fills in the
--     id for GetCI-only types that have no Lua controller table.
--   * TYPE lines show the _nType id when the controller table is absent.
--
-- v4 fixes:
--   * the header is deferred until the type's first runtime method lookup,
--     then dumped on the next frame. v3 read it immediately after GetType,
--     when most COM payloads were still nil.
--   * a module-resident payload is treated as an interface/vtable address;
--     its first qwords are logged instead of only dereferencing once.
--   * the sample userdata is anchored per type so the deferred read cannot
--     race a GC.
--
-- v5 fixes:
--   * the sample is now the receiver that actually performed the first
--     runtime __index lookup, not the first instance ever seen for the type.
--     The v4 header could read an unused/destroyed controller whose payload
--     was nil or stale.
--   * header dumps retry on later lookups (up to 3 attempts) if the payload
--     is still nil.
--   * class-name table extended with the IDs learned in the v2-v4 runs.
--
-- Two sources are combined:
--   1. The Luna controller path: wrap QDR.Luna._create_template_instance /
--      _get_template_instance and the instance's
--      _get_or_create_controller_com_instance, then inspect every controller
--      COM instance the shipped scripts use.
--   2. A bounded, low-rate sweep of QDScript.GO_* handles: ask each one for
--      GetCI and inspect the returned interface. This catches objects that
--      were created before the mod loaded and direct CppCall GetCI sites.
--
-- For each distinct metatable it dumps the __index shape:
--   * table  -> every method name with a type tag (f/cfn/lfn/t/u/...)
--   * function -> debug.getinfo plus upvalue tables (the method map often
--     lives in an upvalue), then wraps __index to log names looked up at
--     runtime. The wrapper delegates to the original and is removed on unload.
--
-- Disable with: rename to probe_ci.lua.off (hot reload picks it up).

local say = DBH.Log

local CFG = {
  budget          = 40000, -- max CI: lines for the whole run
  go_sweep        = true,  -- sample QDScript.GO_* handles
  getci_per_frame = 2,     -- engine calls per frame from the sweep
  getci_cap       = 600,   -- total GetCI probes per session
  getci_delay     = 60,    -- frames before the sweep starts
  obj_log_cap     = 1500,  -- distinct objects logged in detail
  lookup_cap      = 3000,  -- runtime __index keys logged
  method_cap      = 600,   -- methods dumped per idx table
  mt_dump_cap     = 400,   -- metatable keys dumped (max observed is 290)
  method_addrs    = true,  -- append closure address to method entries
}

-- Static class IDs recovered from the retail binary's FUN_140588fb0
-- registrations. This is only for log readability; the probe does not need
-- the names to work. Unknown IDs print as 0xNNNN.
local CLASS_NAMES = {
  [0x10CD] = "MESSAGE_CONTROLLER",
  [0x10AC] = "SCRIPT_DELAY",
  [0x1000] = "CHEAT_CODE_CONTROLLER",
  [0x122E] = "SCRIPT_SOUND_CONTROLLER_POST_EVENT",
  [0x1230] = "UI_EVENT_CONTROLLER",
  [0x1212] = "INPUT_CLIENT_LOG_CONTROLLER",
  [0x1180] = "INPUT_DEVICE_CONNECTION_CONTROLLER",
  [0x1226] = "NETWORK_USER_CONNECTION_CONTROLLER",
  [0x1227] = "NETWORK_CONTROLLER",
  [0x1188] = "WARMING_CONTROLLER",
  [0x10A2] = "VIDEO_CONTROLLER",
  [0x4A3B] = "GAME_OBJECT_REGISTER_CONTROLLER",
  [0x1241] = "PLAYER_INPUT_CONTROLLER",
  [0x4A3E] = "GAME_OBJECT_ACTIVATE_CONTROLLER",
  [0x1189] = "CONTROLLER_SYNC",
  [0x127E] = "WAIT_STREAMING_CONTROLLER",
  [0x115B] = "FADE_CONTROLLER",
  [0x1219] = "TUS_LOAD_VUSER_DATA_FROM_SERVER_CONTROLLER",
  [0x002B] = "VARIABLE_CONTROLLER",
  [0x1247] = "UI_CONTROLLER",
  [0x4A3C] = "GAME_OBJECT_UNREGISTER_CONTROLLER",
  [0x11A2] = "FOOTSTEP_SURFACE_CONTROLLER",
  [0x10C2] = "SEQUENCE_CONTROLLER_PLAY",
  [0x1186] = "GRAPHIC_OPTIONS_CONTROLLER",
  [0x1039] = "TUS_FRIEND_STATISTICS_CONTROLLER",
  [0x123D] = "THOUGHT_LIST_CONTROLLER",
  [0x1229] = "ACTION3D_CONTROLLER",
  [0x0030] = "VARIABLE_CONNECTOR_CONTROLLER",
  [0x1119] = "ANIM_SOUND_CONTROLLER",
  [0x11F3] = "WATCH_ENTITY_CONTROLLER",
  [0x003A] = "COM_INSTANCE_LIST_ITERATOR",
  [0x1038] = "SEQUENCE_CONTROLLER_INSTANTIATE",
  [0x10F5] = "UA_EVENT_CONTROLLER_MPAR",
  [0x1147] = "SCRIPT_ENTITY_CONTROLLER_DISTANCE",
  [0x1014] = "SCRIPT_ENTITY_ONSCREEN_CONTROLLER",
  [0x0FE4] = "SCREEN_SELECTION_CONTROLLER",
  [0x11E2] = "VIBRATE_CONTROLLER",
  [0x0FAE] = "BLEND_CONTROLLER",
  [0x10E3] = "SCRIPT_ENTITY_CONTROLLER_PLAY_CATT",
  [0x0FB7] = "DISTANCE_TRACKER_CONTROLLER",
  [0x1258] = "ROOT_AIM_CONTROLLER",
  [0x0FDB] = "CAMERA_CHARACTER_COLLIDER_CONTROLLER",
  [0x122C] = "SCRIPT_SOUND_CONTROLLER_SOUND_BANK",
  [0x1238] = "TIMED_ENTITY_VALUE_CONTROLLER",
  [0x0FD4] = "CONTROLLER_ENTITY_GOTO_ADDRESS",
  [0x4A3F] = "GAME_OBJECT_DEACTIVATE_CONTROLLER",
  [0x0FC6] = "SCRIPT_ENTITY_CONTROLLER_PLAY_ANIM",
  [0x11EA] = "STAIRS_ZONE_CONTROLLER",
  [0x1095] = "WHEELCHAIR_CONTROLLER",
  [0x1206] = "IK_CONSTRAINT_CONTROLLER",
  [0x0FC0] = "DYNAMIC_POSITION_CONTROLLER",
  [0x1235] = "TRAFFIC_SIGNALS_CONTROLLER",
  [0x36BF] = "APPROACH_CONTROLLER",
}

local function classname(id)
  if type(id) ~= "number" then return "?" end
  local n = math.floor(id + 0.5)
  return CLASS_NAMES[n] or string.format("0x%04X", n)
end

local function fmtval(v)
  local t = type(v)
  if t == "number" then
    if v == math.floor(v) then
      return string.format("%d/0x%X", v, v)
    end
    return tostring(v)
  elseif t == "string" then
    if #v > 120 then v = v:sub(1, 117) .. "..." end
    return string.format("%q", v)
  end
  local ok, s = pcall(tostring, v)
  if ok and #s > 120 then s = s:sub(1, 117) .. "..." end
  return ok and s or "?"
end

local function shortaddr(v)
  local ok, s = pcall(tostring, v)
  if not ok then return "?" end
  local h = s:match("0x(%x+)")
  return h and ("0x" .. h) or s
end

local used = 0
local budget_hit = false

local function L(s)
  if budget_hit then return end
  if used >= CFG.budget then
    budget_hit = true
    say("CI: budget exhausted (" .. CFG.budget .. " lines)")
    return
  end
  used = used + 1
  say(s)
end

local function addr(v)
  local ok, s = pcall(tostring, v)
  if ok then return s end
  return "?"
end

-- Compact type tag: f/cfn/lfn for functions, first letter otherwise.
local dgetinfo = (type(debug) == "table" and type(debug.getinfo) == "function")
                 and debug.getinfo or nil

local function tag(v)
  local t = type(v)
  if t == "function" then
    if dgetinfo then
      local ok, info = pcall(dgetinfo, v, "S")
      if ok and info then
        if info.what == "C" then return "cfn" end
        return "lfn"
      end
    end
    return "fn"
  elseif t == "userdata" then
    -- distinguish lightuserdata (engine pointer) from a full block
    local ok, p = pcall(DBH.Mem.Ptr, v)
    if ok and p ~= nil and type(p) == "userdata" then return "ud" end
    return "u"
  end
  return t:sub(1, 1)
end

local function sortedKeys(t)
  local ks = {}
  local ok = pcall(function()
    for k in pairs(t) do ks[#ks + 1] = k end
  end)
  if not ok then return ks end
  table.sort(ks, function(a, b) return tostring(a) < tostring(b) end)
  return ks
end

-- Dump a name->value table, `perline` entries per log line.
-- When `withAddr` is true, function entries get @<closure address> appended
-- (useful for spotting methods shared between metatables).
-- Returns key count and function count.
local function dumpKeys(label, t, perline, maxn, withAddr)
  local ks = sortedKeys(t)
  local n = #ks
  local lim = maxn or n
  if lim > n then lim = n end
  local fns = 0
  local parts = {}
  L("CI: " .. label .. " keys=" .. n)
  for i = 1, lim do
    local k = ks[i]
    local v = nil
    local ok = pcall(function() v = rawget(t, k) end)
    local tg = ok and tag(v) or "?"
    local tok = tostring(k) .. ":" .. tg
    if withAddr and ok and v ~= nil and (tg == "cfn" or tg == "lfn" or tg == "fn") then
      tok = tok .. "@" .. shortaddr(v)
      fns = fns + 1
    elseif tg == "cfn" or tg == "lfn" or tg == "fn" then
      fns = fns + 1
    end
    parts[#parts + 1] = tok
    if #parts >= perline or i == lim then
      L("CI:   " .. label .. " " .. table.concat(parts, " "))
      parts = {}
    end
  end
  if lim < n then L("CI:   " .. label .. " (+" .. (n - lim) .. " more)") end
  return n, fns
end

local counters = {
  objects = 0, types = 0, methods = 0,
  getci = 0, getci_nil = 0, getci_err = 0,
  lookups = 0,
}

local seen_obj = setmetatable({}, { __mode = "k" })
local seen_mt = setmetatable({}, { __mode = "k" })
local lookup_seen = setmetatable({}, { __mode = "k" })
local wrapped_idx = {} -- mt -> { old=fn, wrapper=fn }
local mt_ids = {}      -- mt -> probe type number
local type_meta = {}   -- mt -> { com_type, proto, get_type, sample, header_done, header_pending }
local type_probed = {}    -- mt -> true once GetType/GetName/GetID ran
local pending_headers = {} -- mts waiting for the first runtime method lookup

local function note_lookup(mt, k, tg, o)
  -- Update the header sample on every lookup until the header succeeds. This
  -- deliberately runs before the per-key de-duplication so a retry after a
  -- nil payload can pick up a different live receiver of the same type.
  local meta = type_meta[mt]
  if meta and not meta.header_done then
    if type(o) == "userdata" then meta.sample = o end
    if not meta.header_pending and meta.sample ~= nil then
      meta.header_pending = true
      pending_headers[#pending_headers + 1] = mt
    end
  end

  local set = lookup_seen[mt]
  if not set then set = {}; lookup_seen[mt] = set end
  if set[k] then return end
  set[k] = true
  counters.lookups = counters.lookups + 1
  if counters.lookups <= CFG.lookup_cap then
    L("CI: LOOKUP #" .. tostring(mt_ids[mt] or 0) .. " " .. tostring(k) .. " -> " .. tg)
  elseif counters.lookups == CFG.lookup_cap + 1 then
    L("CI: LOOKUP cap reached")
  end
end

local function dumpUdataHeader(c)
  local okp, p = pcall(DBH.Mem.Ptr, c)
  if not okp or p == nil then
    L("CI:   header ptr failed")
    return false
  end
  local okv, valid = pcall(DBH.Mem.Valid, p, 56)
  if not okv or not valid then
    L("CI:   header valid failed")
    return false
  end
  local q = {}
  for off = 0, 48, 8 do
    local okr, v = pcall(DBH.Mem.ReadU64At, p, off)
    q[#q + 1] = string.format("+%02X=%s", off, okr and addr(v) or "?")
  end
  L("CI:   ud " .. table.concat(q, " "))

  -- Full userdata layout (Lua 5.1, 64-bit): +0x10 metatable, +0x18 env,
  -- +0x20 len, +0x28 payload. For a COM userdata the payload is the native
  -- instance; the first qword at that address is its vtable. If the payload
  -- itself points into the module, treat it as the interface/vtable address.
  local okr, payload = pcall(DBH.Mem.ReadU64At, p, 40)
  if not okr or payload == nil then
    L("CI:   payload=nil")
    return false
  end
  local oki, inmod = pcall(DBH.Mem.InModule, payload)
  L("CI:   payload=" .. addr(payload) .. " inmodule=" .. tostring(oki and inmod or false))

  -- Show the first qwords at the payload itself. When the payload is a
  -- module/interface address these are the interface slots, not a COM
  -- object's vtable.
  local pq = {}
  for off = 0, 32, 8 do
    local okq, qv = pcall(DBH.Mem.ReadU64At, payload, off)
    pq[#pq + 1] = string.format("+%02X=%s", off, okq and addr(qv) or "?")
  end
  L("CI:   payload-q " .. table.concat(pq, " "))

  if oki and inmod then
    L("CI:   payload in module: treating as interface/vtable")
    return true
  end

  local okvt, vt = pcall(DBH.Mem.ReadU64At, payload, 0)
  if okvt and vt ~= nil then
    local okvi, vtmod = pcall(DBH.Mem.InModule, vt)
    L("CI:   vtable=" .. addr(vt) .. " inmodule=" .. tostring(okvi and vtmod or false))
  else
    L("CI:   vtable=unreadable")
  end
  return true
end

local function observeObject(c, source, name, ctx)
  if c == nil then return end
  local t = type(c)
  if t ~= "table" and t ~= "userdata" then
    L("CI: object " .. tostring(name) .. " unexpected type=" .. t)
    return
  end
  if seen_obj[c] then return end
  seen_obj[c] = true
  counters.objects = counters.objects + 1

  local cid = ctx and ctx.com_type or nil
  local proto = ctx and ctx.proto or nil
  local cin = ctx and ctx.ci_name or nil

  if counters.objects <= CFG.obj_log_cap then
    L(string.format("CI: OBJ #%d src=%s name=%s type=%s addr=%s id=%s class=%s proto=%s ci=%s",
      counters.objects, tostring(source), tostring(name), t, addr(c),
      cid ~= nil and fmtval(cid) or "-",
      cid ~= nil and classname(cid) or "?",
      proto ~= nil and fmtval(proto) or "-",
      cin ~= nil and fmtval(cin) or "-"))
  end

  if t == "table" and counters.objects <= CFG.obj_log_cap then
    local n = 0
    local parts = {}
    pcall(function()
      for k, v in pairs(c) do
        n = n + 1
        if #parts < 12 then parts[#parts + 1] = tostring(k) .. ":" .. tag(v) end
      end
    end)
    L("CI:   own fields n=" .. n .. " " .. table.concat(parts, " "))
  end

  local mt = nil
  local okmt = pcall(function() mt = debug.getmetatable(c) end)
  if not okmt or mt == nil then pcall(function() mt = getmetatable(c) end) end
  if mt == nil then
    L("CI:   no metatable")
    return
  end
  local mtType = type(mt)
  if mtType ~= "table" then
    L("CI:   metatable type=" .. mtType .. " addr=" .. addr(mt))
    return
  end

  local fresh = false
  if not seen_mt[mt] then
    seen_mt[mt] = true
    counters.types = counters.types + 1
    mt_ids[mt] = counters.types
    fresh = true
  end
  local tid = mt_ids[mt]
  local meta = type_meta[mt]
  if not meta then meta = {}; type_meta[mt] = meta end
  -- Anchor one userdata per type for the deferred header read. This keeps
  -- the COM wrapper alive until after the first method call.
  if t == "userdata" and meta.sample == nil then meta.sample = c end

  -- Metadata is learned from the Lua controller table, not from the CI
  -- userdata (reading _ciName on the userdata goes through __index and
  -- returns a C function). A metatable may be first seen via GetCI with no
  -- controller table, then later via Luna with the class ID. Log one META
  -- line when that happens; the per-instance prototype/ciName stay in OBJ.
  if ctx then
    local had = meta.com_type
    local newType = ctx.com_type ~= nil and had == nil
    local changed = ctx.com_type ~= nil and had ~= nil and ctx.com_type ~= had
    if ctx.com_type ~= nil then meta.com_type = ctx.com_type end
    if meta.proto == nil then meta.proto = ctx.proto end
    if not fresh and (newType or changed) then
      L(string.format("CI: META #%d id=%s class=%s proto=%s",
        tid,
        meta.com_type ~= nil and fmtval(meta.com_type) or "-",
        meta.com_type ~= nil and classname(meta.com_type) or "?",
        meta.proto ~= nil and fmtval(meta.proto) or "-"))
    end
  end

  if fresh then
    local nType = nil
    pcall(function() nType = rawget(mt, "_nType") end)
    local idv = meta.com_type
    if idv == nil then idv = nType end
    L(string.format("CI: TYPE #%d mt=%s id=%s class=%s proto=%s nType=%s",
      tid, addr(mt),
      idv ~= nil and fmtval(idv) or "-",
      idv ~= nil and classname(idv) or "?",
      meta.proto ~= nil and fmtval(meta.proto) or "-",
      nType ~= nil and fmtval(nType) or "-"))

    local n, fns = dumpKeys("mt", mt, CFG.method_addrs and 4 or 8,
                            CFG.mt_dump_cap, CFG.method_addrs)
    counters.methods = counters.methods + n
    L("CI:   mt functions=" .. fns)

    if not type_probed[mt] then
      type_probed[mt] = true
      local okT, vt = pcall(function() return c:GetType() end)
      local okN, vn = pcall(function() return c:GetName() end)
      local okI, vi = pcall(function() return c:GetID() end)
      L("CI:   probe GetType=" .. fmtval(vt) ..
        " GetName=" .. fmtval(vn) ..
        " GetID=" .. fmtval(vi))
      if okT and type(vt) == "number" then
        meta.get_type = vt
        if meta.com_type == nil then meta.com_type = vt end
        L("CI:   GetType class=" .. classname(vt))
        if nType ~= nil and vt ~= nType then
          L("CI:   GetType mismatch nType=" .. fmtval(nType) ..
            " GetType=" .. fmtval(vt))
        end
      end
    end

    local idx = nil
    pcall(function() idx = rawget(mt, "__index") end)
    L("CI:   __index type=" .. type(idx) .. " addr=" .. addr(idx))

    if type(idx) == "table" then
      local nidx, fidx = dumpKeys("idx", idx, 6, CFG.method_cap)
      counters.methods = counters.methods + nidx
      L("CI:   method table n=" .. nidx .. " functions=" .. fidx)
    elseif type(idx) == "function" then
      if dgetinfo then
        local oki, info = pcall(dgetinfo, idx, "S")
        if oki and info then
          L("CI:   idxfn what=" .. tostring(info.what) ..
            " src=" .. tostring(info.source) ..
            " line=" .. tostring(info.linedefined) ..
            " nups=" .. tostring(info.nups))
        end
      end
      local nups = 0
      if type(debug) == "table" and type(debug.getupvalue) == "function" then
        for i = 1, 24 do
          local oku, un, uv = pcall(debug.getupvalue, idx, i)
          if not oku or un == nil then break end
          nups = i
          L("CI:   idx up" .. i .. " " .. tostring(un) .. ":" .. tag(uv))
          if type(uv) == "table" then
            dumpKeys("idxup" .. i, uv, 6, CFG.method_cap)
          end
        end
      end
      if nups == 0 then L("CI:   idx has no Lua upvalues (likely C closure)") end

      -- Wrap after inspecting: log every previously unseen lookup, then
      -- delegate. Shared metatable, but the wrapper is observe-only.
      local old = idx
      local wrapper = function(o, k)
        local v = old(o, k)
        pcall(note_lookup, mt, k, tag(v), o)
        return v
      end
      local okw = pcall(function() mt.__index = wrapper end)
      if okw then
        wrapped_idx[mt] = { old = old, wrapper = wrapper }
        L("CI:   idx wrapped (runtime lookups will be logged)")
      else
        L("CI:   idx wrap failed")
      end
    else
      L("CI:   __index missing/odd")
    end
  end
end

-- ---------------------------------------------------------------------------
-- Luna controller path

local installed = false
local install_tries = 0
local saved = {} -- { t=, k=, old=, new= }

local function ctxOf(inst, controllerName)
  local ctx = nil
  pcall(function()
    local ct = inst and inst.controllers and inst.controllers[controllerName]
    if type(ct) == "table" then
      ctx = {
        com_type = ct._com_type,
        proto = ct._prototypeName,
        ci_name = ct._ciName,
      }
    end
  end)
  return ctx
end

local function wrapInstance(inst)
  if type(inst) ~= "table" then return inst end
  if inst._dbh_ci_probe then return inst end
  local orig = inst._get_or_create_controller_com_instance
  if type(orig) ~= "function" then return inst end
  local wrapper = function(self, controllerName)
    local c = orig(self, controllerName)
    pcall(observeObject, c, "luna", controllerName, ctxOf(self, controllerName))
    return c
  end
  inst._get_or_create_controller_com_instance = wrapper
  saved[#saved + 1] = { t = inst, k = "_get_or_create_controller_com_instance", old = orig, new = wrapper }
  saved[#saved + 1] = { t = inst, k = "_dbh_ci_probe", old = nil, new = true }
  inst._dbh_ci_probe = true
  return inst
end

local function scanExisting()
  local count = 0
  pcall(function()
    for _, tpl in pairs(QDR) do
      if type(tpl) == "table" and type(tpl.instances) == "table" then
        for _, inst in pairs(tpl.instances) do
          if type(inst) == "table" then
            wrapInstance(inst)
            count = count + 1
            if type(inst.controllers) == "table" then
              for cname, ct in pairs(inst.controllers) do
                if type(ct) == "table" and ct._Instance ~= nil then
                  pcall(observeObject, ct._Instance, "existing", cname, {
                    com_type = ct._com_type,
                    proto = ct._prototypeName,
                    ci_name = ct._ciName,
                  })
                end
              end
            end
          end
        end
      end
    end
  end)
  return count
end

local function install()
  if installed then return true end
  install_tries = install_tries + 1
  local Luna = QDR and QDR.Luna
  if type(Luna) ~= "table" then
    if install_tries <= 6 then L("CI: QDR.Luna not ready (try " .. install_tries .. ")") end
    return false
  end
  local create = Luna._create_template_instance
  local get = Luna._get_template_instance
  if type(create) ~= "function" then
    if install_tries <= 6 then L("CI: _create_template_instance missing") end
    return false
  end

  local createWrapper = function(...)
    local inst = create(...)
    return wrapInstance(inst)
  end
  Luna._create_template_instance = createWrapper
  saved[#saved + 1] = { t = Luna, k = "_create_template_instance", old = create, new = createWrapper }

  if type(get) == "function" then
    local getWrapper = function(...)
      local inst = get(...)
      return wrapInstance(inst)
    end
    Luna._get_template_instance = getWrapper
    saved[#saved + 1] = { t = Luna, k = "_get_template_instance", old = get, new = getWrapper }
  end

  local n = scanExisting()
  installed = true
  L("CI: installed; existing instances=" .. n)
  return true
end

-- ---------------------------------------------------------------------------
-- GetCI sweep over QDScript.GO_* handles

local queue, qhead = {}, 1
local queued = {}
local attempted = 0
local sweep_started = false

-- The five direct GetCI interfaces from the first run, plus the two known
-- per-object handles from the static census. These go to the front.
local SWEEP_PRIORITY = {
  ["GO_e295add4a87d4b18"] = true,
  ["GO_7c310a896280f4bf"] = true,
  ["GO_b31ecf7d661f93b0"] = true,
  ["GO_3b8f1f60b26d845c"] = true,
  ["GO_3ba6081cac1526fb"] = true,
  ["GO_4749ec15090353db"] = true,
  ["GO_b82a91da76f2a792"] = true,
}

local function refillQueue()
  if type(QDScript) ~= "table" then return end
  local added = 0
  local function add(k)
    if type(k) == "string" and k:sub(1, 3) == "GO_" and not queued[k] then
      queued[k] = true
      queue[#queue + 1] = k
      added = added + 1
    end
  end
  pcall(function()
    for k in pairs(SWEEP_PRIORITY) do
      if QDScript[k] ~= nil then add(k) end
    end
    for k in pairs(QDScript) do add(k) end
  end)
  if added > 0 and not sweep_started then
    sweep_started = true
    L("CI: sweep queued " .. added .. " GO_* handles (priority first)")
  end
end

local function sweepStep(frame)
  if not CFG.go_sweep then return end
  if frame < CFG.getci_delay then return end
  if attempted >= CFG.getci_cap then return end

  if qhead > #queue then
    refillQueue()
    if qhead > #queue then return end
  end

  for _ = 1, CFG.getci_per_frame do
    if attempted >= CFG.getci_cap then break end
    local k = queue[qhead]
    qhead = qhead + 1
    if k == nil then break end
    attempted = attempted + 1

    local obj = nil
    pcall(function() obj = QDScript[k] end)
    local go = nil
    if type(obj) == "table" then
      go = obj[""]
    elseif type(obj) == "userdata" then
      go = obj
    end
    if go ~= nil then
      local ok, c = pcall(CppCall, go, "GetCI")
      if ok then
        if c == nil then
          counters.getci_nil = counters.getci_nil + 1
        else
          counters.getci = counters.getci + 1
          pcall(observeObject, c, "GetCI", k)
        end
      else
        counters.getci_err = counters.getci_err + 1
        if counters.getci_err <= 8 then
          L("CI: GetCI error on " .. tostring(k) .. ": " .. tostring(c))
        end
      end
    end
    if attempted % 100 == 0 then
      L("CI: sweep attempted=" .. attempted .. " objects=" .. counters.getci ..
        " types=" .. counters.types .. " nil=" .. counters.getci_nil ..
        " err=" .. counters.getci_err)
    end
  end
end

-- ---------------------------------------------------------------------------
-- Static inventory (one shot, after install)

local staticDone = false

local function dumpStatic()
  staticDone = true
  L("CI: === probe_ci v5 start budget=" .. CFG.budget .. " ===")
  local okb, mb = pcall(DBH.Mem.Base)
  L("CI: mem base=" .. (okb and addr(mb) or "?"))
  L("CI: QDR=" .. type(QDR) .. " QDScript=" .. type(QDScript) ..
    " QDT=" .. type(QDT) .. " QDTmp=" .. type(QDTmp) ..
    " controllerMT=" .. type(controllerMT))

  if type(QDR) == "table" then dumpKeys("QDR", QDR, 8, 40) end

  if type(QDT) == "table" then
    local ks = sortedKeys(QDT)
    local counts = {}
    local com = {}
    for _, k in ipairs(ks) do
      local v = nil
      pcall(function() v = QDT[k] end)
      local t = type(v)
      counts[t] = (counts[t] or 0) + 1
      if type(k) == "string" and k:sub(1, 4) == "COM_" then com[#com + 1] = k end
    end
    local ct = {}
    for t, n in pairs(counts) do ct[#ct + 1] = t .. "=" .. n end
    table.sort(ct)
    L("CI: QDT n=" .. #ks .. " " .. table.concat(ct, " "))
    for i = 1, #com, 6 do
      local last = i + 5
      if last > #com then last = #com end
      local parts = {}
      for j = i, last do parts[#parts + 1] = com[j] end
      L("CI:   COM " .. table.concat(parts, " "))
    end
  end

  if type(QDScript) == "table" then
    local n = 0
    for _ in pairs(QDScript) do n = n + 1 end
    L("CI: QDScript n=" .. n)
  end

  local okc, cmt = pcall(function() return controllerMT end)
  if okc and cmt ~= nil then
    L("CI: controllerMT type=" .. type(cmt) .. " addr=" .. addr(cmt))
    if type(cmt) == "table" then
      dumpKeys("controllerMT", cmt, 8, 40)
      local idx = rawget(cmt, "__index")
      L("CI: controllerMT.__index type=" .. type(idx))
      if type(idx) == "table" then dumpKeys("controllerMT.idx", idx, 6, CFG.method_cap) end
    end
  else
    L("CI: controllerMT unavailable")
  end

  local okq, qcmt = pcall(function() return QDT and QDT.controllerMT end)
  if okq and qcmt ~= nil then
    L("CI: QDT.controllerMT type=" .. type(qcmt) .. " addr=" .. addr(qcmt))
  end
end

-- ---------------------------------------------------------------------------
-- Lifecycle

local function flushPendingHeaders()
  if #pending_headers == 0 then return end
  local list = pending_headers
  pending_headers = {}
  for _, mt in ipairs(list) do
    local meta = type_meta[mt]
    if meta and not meta.header_done and meta.sample ~= nil then
      local tid = tostring(mt_ids[mt] or 0)
      meta.header_pending = false
      meta.header_attempts = (meta.header_attempts or 0) + 1
      L("CI: header #" .. tid .. " attempt " .. meta.header_attempts .. " after runtime lookup")
      local ok, got = pcall(dumpUdataHeader, meta.sample)
      if ok and got then
        meta.header_done = true
      elseif meta.header_attempts >= 3 then
        meta.header_done = true
        L("CI: header #" .. tid .. " giving up after " .. meta.header_attempts .. " attempts")
      end
      -- Otherwise leave header_done=false; the next lookup re-queues it.
    end
  end
end

DBH.OnUnload(function()
  for i = #saved, 1, -1 do
    local e = saved[i]
    pcall(function()
      if e.t[e.k] == e.new then e.t[e.k] = e.old end
    end)
  end
  for mt, e in pairs(wrapped_idx) do
    pcall(function()
      if rawget(mt, "__index") == e.wrapper then mt.__index = e.old end
    end)
  end
  -- Use say() directly: the budget may already be exhausted, and the final
  -- counters must still land in the log.
  say("CI: unloaded; objects=" .. counters.objects ..
    " types=" .. counters.types ..
    " methods=" .. counters.methods ..
    " getci=" .. counters.getci ..
    " nil=" .. counters.getci_nil ..
    " err=" .. counters.getci_err ..
    " lookups=" .. counters.lookups)
  pcall(function()
    if type(DBH.LogFlush) == "function" then DBH.LogFlush() end
  end)
end)

local okInit, initErr = pcall(install)
if not okInit then L("CI: install error: " .. tostring(initErr)) end

DBH.OnFrame(function(frame)
  if not installed then
    local ok, err = pcall(install)
    if not ok and install_tries <= 6 then
      L("CI: install retry error: " .. tostring(err))
    end
  end
  if installed and not staticDone then
    local ok, err = pcall(dumpStatic)
    if not ok then L("CI: dumpStatic error: " .. tostring(err)) end
  end
  if installed then
    if frame > 0 and frame % 600 == 0 then
      L("CI: alive frame=" .. frame ..
        " objects=" .. counters.objects ..
        " types=" .. counters.types ..
        " lookups=" .. counters.lookups)
    end
    local ok, err = pcall(sweepStep, frame)
    if not ok then L("CI: sweep error: " .. tostring(err)) end
    local okh, herr = pcall(flushPendingHeaders)
    if not okh then L("CI: header flush error: " .. tostring(herr)) end
  end
end)
