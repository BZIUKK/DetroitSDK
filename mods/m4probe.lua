-- m4probe.lua — M4 add-a-script spike, stage 1 (read-only probe).
--
-- M4 asks: can a mod register a *new* script through the engine's own template
-- system? Before attempting anything, this probe only *reads* the surface:
--
--   * does QDR / QDR.Luna exist, and is Luna a table or a userdata?
--   * which template verbs are reachable (type only, never called blind)?
--   * does the shipped-script path QDR.QDScript.Luna also resolve?
--
-- Every access is pcall-wrapped so a userdata __index that faults is a logged
-- error, not a crash. Nothing is created here; the guarded create attempt is
-- stage 2 (m4add.lua), enabled only after this probe reports a function.
--
-- Prefix "M4:" in DBHook.log. Bounded so it cannot stall the loader.

local say = DBH.Log
local function tag(s) say("M4: " .. s) end

local function sortedKeys(t)
  local ks = {}
  for k in pairs(t) do ks[#ks + 1] = tostring(k) end
  table.sort(ks)
  return ks
end

-- Resolve `path` (dotted, from `root`) reporting the failure of the access
-- itself rather than of a call.
local function probeGet(root, name)
  local ok, v = pcall(function() return root[name] end)
  if not ok then return "ERR((index)) " .. tostring(v) end
  return type(v)
end

-- Template/instance verbs named by the recovered Luna runtime
-- (docs/script-model.md S2). We only report their type here.
local TEMPLATE_VERBS = {
  "_create_template", "_get_template", "_delete_template",
  "_create_template_instance", "_get_template_instance", "_delete_template_instance",
  "_create_instance", "_get_instance", "_delete_instance", "_set_behavior",
  "_get_or_create_controller_com_instance", "_destroy_controller_com_instance",
}
local INSTANCE_KEYS = {
  "_template_uuid", "_prototypeName", "_runtime_id", "_name",
}

local done = false

local function run()
  if done then return end
  if type(QDR) ~= "table" then return end          -- wait for the Luna root
  local luna = QDR.Luna
  if luna == nil then return end
  done = true

  tag("start (DBH " .. tostring(DBH.version) .. ")")
  tag("QDR = " .. type(QDR))

  local names = sortedKeys(QDR)
  tag("QDR keys (" .. #names .. "): " .. table.concat(names, ", "))

  tag("QDR.Luna = " .. type(luna))
  for _, k in ipairs(TEMPLATE_VERBS) do
    tag("Luna." .. k .. " -> " .. probeGet(luna, k))
  end
  for _, k in ipairs(INSTANCE_KEYS) do
    tag("Luna[key]." .. k .. " -> " .. probeGet(luna, k))
  end

  local qds = QDR.QDScript
  tag("QDR.QDScript = " .. type(qds))
  if type(qds) == "table" then
    tag("QDR.QDScript.Luna = " .. probeGet(qds, "Luna"))
    local n = 0
    for _ in pairs(qds) do n = n + 1 end
    tag("QDR.QDScript entries = " .. n)
  end

  -- The controller the shipped scripts use for the script context.
  local ctl = QDScript and QDScript["GC_SCRIPT_CONTEXT"]
  tag("QDScript.GC_SCRIPT_CONTEXT = " .. type(ctl))
  if type(ctl) == "table" then tag("  [\"\" ] slot = " .. tostring(ctl[""])) end

  -- Is there already a template registry we could collide with?
  tag("templates visible = " .. probeGet(luna, "_get_template"))
  tag("probe done")
end

-- Luna may not be up at mod-load time; retry on the first frames, then stop.
local frames = 0
DBH.OnFrame(function(frame)
  if done then return end
  frames = frames + 1
  if frames > 900 then return end
  local ok, err = pcall(run)
  if not ok then tag("error: " .. tostring(err)) done = true end
end)

local ok, err = pcall(run)
if not ok then tag("error(load): " .. tostring(err)) end
