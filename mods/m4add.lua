-- M4 stage 3: ADD a script the way a SHIPPED script does, then drive it through
-- Luna's own dispatch so we can prove the added code actually runs
-- (docs/qdlua-tool.md S5/S8).
--
-- Recovered by disassembling the engine's embedded @luna.lua and a shipped
-- template script (tools/qdlua/lua51_disasm.py; tools/bigfile/extract_lua.py write):
--
--   QDR.Luna._create_template(uuid, tag, name, nodes, functions)
--     t._uuid / t._runtime_id / t._name / t.nodes = nodes / t.functions = functions
--     t.instances = {} ; setmetatable(t, template_mt) ; QDR[uuid] = t
--
--   QDR.Luna._create_template_instance(uuid, tag, go)
--     -> _get_template(uuid, tag):_create_instance(tag, go)
--     inst._template_uuid / inst._context = tag / inst._thisObject = go
--
--   inst.__index delegates "nodes"/"functions"/"instances" to the template, so
--   inst.OnInit is NEVER a field. Handlers live in
--   template.nodes[nodeName][handlerName] and are invoked by
--       Luna._call_internal_function(self, nodeName, handlerName)
--           -> self.nodes[nodeName][handlerName](node, self)
--
-- A shipped script therefore passes
--   nodes = { GC_SCRIPT_CONTEXT = { OnRegistered=..., OnInit=..., OnUnregistered=... } }
--   functions = {}
--
-- Stage 2b/2c proved registration + instantiation on a real game object work.
-- Stage 3 mirrors the shipped shape and calls the dispatcher directly.
-- Every engine call is pcall-wrapped; nothing here can take the game down.

local say = DBH.Log

local UUID = "dbh00000-0000-4000-8000-000000000004"
local TAG  = "dbh0000000000004"
local NAME = "[DBH] M4 Add Spike 4"

local counts = {}
local function note(k)
  counts[k] = (counts[k] or 0) + 1
  say("M4: ** " .. k .. " fired ** (call " .. counts[k] .. ")")
end

-- Fresh closure per handler name (Lua 5.1 loop variables are shared).
local function mk(k)
  return function(node, self) note(k) end
end

-- Read a field defensively: a metatable __index may fault on an unknown key.
local function field(o, k)
  if o == nil then return nil end
  local ok, v = pcall(function() return o[k] end)
  if ok then return v end
  return nil
end

local function call(label, fn, ...)
  if type(fn) ~= "function" then
    say("M4: " .. label .. " -> no function")
    return nil
  end
  local ok, v = pcall(fn, ...)
  if ok then
    say("M4: " .. label .. " -> ok " .. tostring(v) .. " [" .. type(v) .. "]")
    return v
  end
  say("M4: " .. label .. " -> ERR " .. tostring(v))
  return nil
end

local function teardown(Luna)
  call("_delete_template_instance(uuid,tag)", Luna._delete_template_instance, UUID, TAG)
  call("_delete_template(uuid,tag)", Luna._delete_template, UUID, TAG)
end

local function main()
  say("M4: stage3 start (DBH " .. tostring(DBH.version) .. ")")
  local Luna = QDR and QDR.Luna
  if type(Luna) ~= "table" then
    say("M4: QDR.Luna missing; aborting")
    return
  end

  local probe = {
    OnRegistered   = mk("OnRegistered"),
    OnInit         = mk("OnInit"),
    OnUnregistered = mk("OnUnregistered"),
  }
  local nodes = { GC_SCRIPT_CONTEXT = probe }
  local funcs = {}

  local tmpl = call("_create_template(5)", Luna._create_template, UUID, TAG, NAME, nodes, funcs)
  if tmpl == nil then
    say("M4: registration failed")
    return
  end
  say("M4: tmpl._uuid=" .. tostring(field(tmpl, "_uuid")) ..
      " tmpl._runtime_id=" .. tostring(field(tmpl, "_runtime_id")) ..
      " tmpl._name=" .. tostring(field(tmpl, "_name")))
  say("M4: tmpl.nodes==nodes -> " .. tostring(field(tmpl, "nodes") == nodes) ..
      " type(tmpl.functions)=" .. type(field(tmpl, "functions")) ..
      " type(tmpl.instances)=" .. type(field(tmpl, "instances")))

  local inst = call("_create_template_instance", Luna._create_template_instance,
                    UUID, TAG, QDR and QDR.GameManager)
  if inst == nil then
    say("M4: no instance")
    teardown(Luna)
    return
  end

  say("M4: inst._template_uuid=" .. tostring(field(inst, "_template_uuid")) ..
      " inst._context=" .. tostring(field(inst, "_context")))
  say("M4: inst.nodes==nodes -> " .. tostring(field(inst, "nodes") == nodes) ..
      " type(inst.functions)=" .. type(field(inst, "functions")) ..
      " type(inst.instances)=" .. type(field(inst, "instances")))
  say("M4: type(inst._call_internal_function)=" .. type(field(inst, "_call_internal_function")) ..
      " type(inst._call_user_function)=" .. type(field(inst, "_call_user_function")) ..
      " type(inst._set_behavior)=" .. type(field(inst, "_set_behavior")))

  -- Luna's real dispatch path: inst:nodes[node][handler](node, inst).
  for _, h in ipairs({ "OnRegistered", "OnInit", "OnUnregistered" }) do
    local ok, err = pcall(function()
      inst:_call_internal_function("GC_SCRIPT_CONTEXT", h)
    end)
    say("M4: dispatch " .. h .. " -> " .. (ok and "ok" or ("ERR " .. tostring(err))))
  end

  -- The (unset) user-function map: shape is { handlerName = nodeName }.
  inst._user_functions = { OnInit = "GC_SCRIPT_CONTEXT", OnRegistered = "GC_SCRIPT_CONTEXT" }
  local ok, err = pcall(function() inst:_call_user_function("OnInit") end)
  say("M4: _call_user_function OnInit -> " .. (ok and "ok" or ("ERR " .. tostring(err))))

  local total = 0
  for k, v in pairs(counts) do
    total = total + v
    say("M4: fired " .. k .. " x" .. v)
  end
  if total == 0 then
    say("M4: NO handler fired")
  else
    say("M4: handlers fired total=" .. total)
  end

  teardown(Luna)
  call("_get_template after teardown", Luna._get_template, UUID, TAG)
  say("M4: stage3 done")
end

local frames = 0
local done = false
DBH.OnFrame(function(frame)
  if done then return end
  frames = frames + 1
  if QDR and QDR.Luna then
    done = true
    local ok, err = pcall(main)
    if not ok then say("M4: ERROR " .. tostring(err)) end
  elseif frames > 900 then
    done = true
    say("M4: timeout waiting for QDR.Luna")
  end
end)
