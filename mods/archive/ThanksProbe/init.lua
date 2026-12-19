-- ThanksProbe: temporary diagnostic for the ContentRestored THANKS unlock.
--
-- The shipped THANKS condition uses (bHankHelpedInterrogation) == (false) in
-- slot C and leaves slot A empty; ContentRestored fills slot A with the
-- == (true) node and inverts slot C. bHankHelpedInterrogation is declared by the
-- Police Works bank, so only GO_d219b70d2142240 is expected to own it (the
-- CrossScene 01 debug cheat uses that holder too). This probe logs both holders
-- and the ZInterrogationDoor branch string once per distinct state, so the log
-- shows whether the flag write is visible to the engine. Press F8 in Police
-- Works to evaluate the bank expression values once.
--
-- Fast record check: press F9 while in Police Works to force the flag true
-- (press F9 again to restore false). That bypasses The Interrogation, so a
-- chapter-select load can confirm the THANKS record and evaluator on their own.
--
-- Reads are pcall'd: a holder from another scene is usually unavailable and
-- CppCall faults (DBHook's crash guard recovers it).
--
-- Delete this folder once the answer is recorded.

local FLAG = "5585cafa-d839-433c-b476-decbae0b0b6f"  -- bHankHelpedInterrogation
local INTERRO_HOLDER = "GO_b7ae6ac98f1eac10"          -- The Interrogation variables
local POLICE_HOLDER = "GO_d219b70d2142240"            -- Police Works variables

local SWITCH_VAR = "b75dfad0-7e30-45d7-8601-73294d43731c"  -- sStringID
local SWITCH_OBJ = "GO_2e6ee68a2ba03afa"                    -- ZInterrogationDoor

local CHAPTER_INTERRO = "0401C The Interrogation"
local CHAPTER_POLICE = "0301C Police Works"

-- DBH.Game.Flow.GetChapterId() is the chapter of the last *save path*, not the live
-- scene (it can stay on the previous chapter during a whole scene). GM
-- strSceneName is the label the storyboard sets when it launches a scene, so
-- the probe and the F9/F8 keys use it instead.
local SCENE_VAR = "e0ceec34-3cc2-4ae8-b5b2-bd7477dc9fed"  -- GM strSceneName
local SCENE_OBJ = "GO_4d4a19cbbd3d106e"                    -- storyboard variable holder

local function read_scene()
  local ok, value = pcall(DBH.Game.Vars.GetString, SCENE_VAR, SCENE_OBJ)
  if not ok or type(value) ~= "string" or value == "" then
    return nil
  end
  return value
end

-- Fast record check: F9 toggles a forced `true` while in Police Works. F8
-- logs the bank expression values once (the == (true) node and controls). The
-- normal ContentRestored watcher does not write on a direct chapter-select load
-- (it has no interrogation state), so this does not fight it.
local FORCE_KEY = "F9"
local DIAG_KEY = "F8"
local force_on = false
local force_reported = false
local force_error_logged = false

local function fmt(value, why)
  if value == nil then
    return "nil" .. (why and ("/" .. tostring(why)) or "")
  end
  return tostring(value)
end

local function read_bool(holder)
  local ok, value, why = pcall(DBH.Game.Vars.GetBool, FLAG, holder)
  if not ok then
    return nil, value
  end
  return value, why
end

local function read_branch()
  local ok, value, why = pcall(DBH.Game.Vars.GetString, SWITCH_VAR, SWITCH_OBJ)
  if not ok then
    return "err/" .. tostring(value)
  end
  if value == nil then
    return "nil/" .. tostring(why)
  end
  return value == "" and "(empty)" or value
end

local last = nil

-- One-shot write probe: the in-script SetVariableBool has never been observed to
-- take effect (the flag stayed false even when the topJauge_Hanksave branch
-- ran). This isolates the write path from the script: set the flag under each
-- holder, read both back, then restore false. Runs once, in Police Works.
local selftest_done = false

local function set_bool(holder, value)
  local ok, written, why = pcall(DBH.Game.Vars.SetBool, FLAG, holder, value)
  if not ok then
    return "err:" .. tostring(written)
  end
  if written == false then
    return "reject:" .. tostring(why)
  end
  return "ok"
end

local function write_selftest(scene)
  if selftest_done or scene ~= CHAPTER_POLICE then
    return
  end
  selftest_done = true
  local parts = {}
  local function sample(tag)
    local a, aw = read_bool(INTERRO_HOLDER)
    local b, bw = read_bool(POLICE_HOLDER)
    parts[#parts + 1] = tag .. ":i=" .. fmt(a, aw) .. ",p=" .. fmt(b, bw)
  end
  sample("start")
  parts[#parts + 1] = "setP1=" .. set_bool(POLICE_HOLDER, true)
  sample("afterP1")
  parts[#parts + 1] = "setI1=" .. set_bool(INTERRO_HOLDER, true)
  sample("afterI1")
  parts[#parts + 1] = "setP0=" .. set_bool(POLICE_HOLDER, false)
  sample("afterP0")
  parts[#parts + 1] = "setI0=" .. set_bool(INTERRO_HOLDER, false)
  sample("afterI0")
  DBH.Log("ThanksProbe: WRITETEST " .. table.concat(parts, " | "))
end

-- Expression probe: Evaluate() takes the id as a *signed decimal* of the eight
-- id bytes read little-endian. These are the THANKS record's condition node, its
-- ==(true) sibling node, the two bare expressions they point at, and the DESK
-- node as a control. If a node id does not resolve here, the choice table's
-- condition cannot be the visibility gate (the engine would be failing open).
local EXPRS = {
  { "node_false", "-8913265512514649445" },  -- 9b02d3a93db84d84 (shipped THANKS)
  { "node_true",  "-4581989084654349220" },  -- 5cd47534348169c0 (mod target)
  { "expr_true",  "5358776455899362469" },   -- a5b49b6ccb325e4a
  { "expr_false", "-2168890662500612526" },  -- 5246fd086f8de6e1
  { "node_desk",  "-8810012827597360345" },  -- 27b36cc0028cbc85 (control)
}

local function expression_service()
  if type(QDScript) ~= "table" then return nil end
  local svc = QDScript.GC_SCRIPT_EXPRESSIONS
  if type(svc) ~= "table" then return nil end
  return svc[""]
end

local function expression_holder()
  if type(QDScript) ~= "table" then return nil end
  local go = QDScript[POLICE_HOLDER]
  if type(go) ~= "table" then return nil end
  return go[""]
end

local function read_expressions()
  local svc = expression_service()
  local holder = expression_holder()
  if not svc or not holder then
    return "unavailable"
  end
  local parts = {}
  for i = 1, #EXPRS do
    local name, id = EXPRS[i][1], EXPRS[i][2]
    local ok, value, why = pcall(CppCall, svc, "Evaluate", id, holder)
    if not ok then
      parts[#parts + 1] = name .. "=err"
    elseif value == nil then
      parts[#parts + 1] = name .. "=nil"
    else
      parts[#parts + 1] = name .. "=" .. tostring(value)
    end
  end
  return table.concat(parts, " ")
end

DBH.OnFrame(function()
  local scene = read_scene()
  local flow = DBH.Game and DBH.Game.Flow
  local get_chapter = (flow and flow.GetChapterId) or (DBH.Game and DBH.Game.GetChapterId)
  local chapter = get_chapter and get_chapter() or nil
  if scene ~= CHAPTER_INTERRO and scene ~= CHAPTER_POLICE then
    last = nil
    return
  end

  if scene == CHAPTER_POLICE and DBH.Input and DBH.Input.WasPressed(FORCE_KEY) then
    force_on = not force_on
    force_reported = false
    force_error_logged = false
    if not force_on then
      pcall(DBH.Game.Vars.SetBool, FLAG, POLICE_HOLDER, false)
    end
    DBH.Log("ThanksProbe: force " .. (force_on and "ON (true)" or "OFF (false)"))
  end

  if scene == CHAPTER_POLICE and force_on then
    local ok, written, why = pcall(DBH.Game.Vars.SetBool, FLAG, POLICE_HOLDER, true)
    local after = read_bool(POLICE_HOLDER)
    if after == true then
      if not force_reported then
        force_reported = true
        DBH.Log("ThanksProbe: FORCE true readback=true")
      end
    elseif not force_error_logged and ((not ok) or written == false) then
      force_error_logged = true
      DBH.Log("ThanksProbe: FORCE write failed: " ..
              tostring((not ok) and written or why))
    end
  end

  if scene == CHAPTER_POLICE and DBH.Input and DBH.Input.WasPressed(DIAG_KEY) then
    DBH.Log("ThanksProbe: expr=" .. read_expressions())
  end

  local interrog, interrog_why = read_bool(INTERRO_HOLDER)
  local police, police_why = read_bool(POLICE_HOLDER)

  write_selftest(scene)

  local branch = "-"
  if scene == CHAPTER_INTERRO then
    branch = read_branch()
  end

  local line = string.format(
    "scene=%s | chapter=%s | flag@interro=%s flag@police=%s | branch=%s",
    scene, tostring(chapter), fmt(interrog, interrog_why), fmt(police, police_why), branch)

  if line ~= last then
    last = line
    DBH.Log("ThanksProbe: " .. line)
  end
end)
