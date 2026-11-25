-- luna_probe2.lua -- second-stage read-only probe of the Luna template registry.
-- Question: can a mod reach the registered "Storyboard map" template (and mutate
-- SCRIPT_BLOCK_10.Run) before/after it is instantiated?
local say = DBH.Log
local TARGET = "8586c964-1ead-4561-8e99-9746b047760b" -- Storyboard map template

local function sortedKeys(t)
  local ks = {}
  for k in pairs(t) do ks[#ks + 1] = tostring(k) end
  table.sort(ks)
  return ks
end

local function brief(v)
  local tv = type(v)
  if tv == "table" then
    local n = 0
    for _ in pairs(v) do n = n + 1 end
    return "table(" .. n .. ")"
  elseif tv == "function" then
    return "function(" .. tostring(v) .. ")"
  elseif tv == "string" then
    return "string<" .. #v .. ">"
  end
  return tv .. "(" .. tostring(v) .. ")"
end

local function dump(label, t, cap)
  cap = cap or 40
  local ks = sortedKeys(t)
  say("LUNA2: " .. label .. " count=" .. #ks)
  for i = 1, math.min(#ks, cap) do
    say("LUNA2: " .. label .. "[" .. ks[i] .. "] = " .. brief(t[ks[i]]))
  end
  if #ks > cap then say("LUNA2: " .. label .. " ... truncated at " .. cap) end
end

-- Persistent change detection: only log when the observed shape changes.
local last_sig = nil

local function describeTemplate(label, tpl)
  if type(tpl) ~= "table" then
    return label .. "=" .. brief(tpl)
  end
  local parts = { label .. "=" .. brief(tpl) }
  for _, key in ipairs({ "SCRIPT_BLOCK_10", "SCRIPT_BLOCK_56", "SCRIPT_BLOCK_149", "nodes", "functions", "_context", "_thisObject" }) do
    local v = tpl[key]
    if v ~= nil then
      parts[#parts + 1] = key .. ":" .. brief(v)
      if type(v) == "table" and v.Run ~= nil then
        parts[#parts + 1] = key .. ".Run:" .. brief(v.Run)
      end
    end
  end
  return table.concat(parts, " ")
end

local function check()
  local sig = {}
  local nqdr = 0
  for _ in pairs(QDR) do nqdr = nqdr + 1 end
  sig[#sig + 1] = "qdrKeys=" .. nqdr

  -- (a) direct index into QDR
  local direct = QDR[TARGET]
  sig[#sig + 1] = "QDR[TARGET]=" .. brief(direct)
  if type(direct) == "table" then
    dump("QDR[TARGET]", direct, 40)
  end

  -- (b) _get_template
  if type(QDR.Luna._get_template) == "function" then
    local ok, tpl = pcall(QDR.Luna._get_template, TARGET)
    if ok then
      sig[#sig + 1] = describeTemplate("_get_template", tpl)
      if type(tpl) == "table" then
        dump("TEMPLATE", tpl, 40)
        if type(tpl.SCRIPT_BLOCK_10) == "table" then
          dump("TEMPLATE.SCRIPT_BLOCK_10", tpl.SCRIPT_BLOCK_10, 20)
        end
      end
    else
      sig[#sig + 1] = "_get_template err=" .. tostring(tpl)
    end
  else
    sig[#sig + 1] = "_get_template missing"
  end

  local joined = table.concat(sig, " | ")
  if joined ~= last_sig then
    last_sig = joined
    say("LUNA2: ---- change ----")
    say("LUNA2: " .. joined)
  end
end

-- (c) Wrap _create_template so we learn every template guid the engine registers,
-- and so we can prove whether mutating the node table before the native call
-- survives. Does NOT patch anything yet -- only logs and records.
if not _G.__luna2_wrapped and type(QDR) == "table" and type(QDR.Luna) == "table"
   and type(QDR.Luna._create_template) == "function" then
  _G.__luna2_wrapped = true
  local orig_create = QDR.Luna._create_template
  local calls = 0
  QDR.Luna._create_template = function(guid, ...)
    calls = calls + 1
    if calls <= 200 then
      say("LUNA2: _create_template(" .. tostring(guid) .. ") argn=" .. select("#", ...))
    end
    if calls == 200 then
      say("LUNA2: _create_template call log capped at 200")
    end
    return orig_create(guid, ...)
  end
  say("LUNA2: wrapped _create_template")
end

local frame = 0
DBH.OnFrame(function()
  frame = frame + 1
  if frame >= 30 and frame % 180 == 0 then
    local ok, err = pcall(check)
    if not ok then say("LUNA2: check error: " .. tostring(err)) end
  end
end)

say("LUNA2: probe2 loaded, target=" .. TARGET)
