-- skip_chapters.lua -- Tier 3a storyboard rewrites for the live session.
--
-- Everything here is a wrapper over nodes of the live "Storyboard map"
-- template (8586c964-1ead-4561-8e99-9746b047760b). Nothing edits a .qdsav and
-- nothing dispatches a save reload, so the live variable container (flags,
-- relationship scores, choices) survives.
--
--   1. The Hostage exit lands directly in "Partners" (0201C Teammates),
--      skipping The Opening / Shades of Color / A New Home / The Painter.
--
--   2. From The Dead (0301M Mass Grave) is redirected to Police Works (0301C).
--
--   3. Kara's gun/window flags are seeded when Stormy Night begins, so
--      skipping A New Home does not cost the player the pistol.
--
-- See docs/storyboard-graph.md for the scene table, the game's own chapter
-- numbering, the ["Scene Switch"] dispatch and the branch analysis that
-- these targets come from.

local say = DBH.Log

-- ---------------------------------------------------------------------------
-- Storyboard constants
-- ---------------------------------------------------------------------------

local TEMPLATE_UUID  = "8586c964-1ead-4561-8e99-9746b047760b" -- "Storyboard map"
local NEXT_SCENE_VAR = "102e58d5-e6c3-4a37-8799-f387e6dcdcb8" -- next-scene game object
local HOLDER_GO      = "GO_6fa4ea80cd0e2183"                 -- storyboard variable holder
local MASS_GRAVE_GO  = "GO_3fe48b853c100d21"                 -- 0301M Mass Grave

-- Kara gun/window flags (0101KGunFound / 0101KWindowOpened). These are the
-- exact GUIDs the shipped debug cheats in fCheatsManager write and the exact
-- GUIDs gameplay reads, always on the same holder:
--   fGoUpstairs.IF.Test, fCorridorHide, fToddEncounters, fThoughtManager.IF_4.
-- NOTE: 6d2490a7-fe67-4bdc-ba6d-0c946dbce199 is NOT a flag -- it is the cheat
-- menu's selected-label *string*. Writing it silently does nothing.
local GUN_FLAG     = "ce551839-a859-415d-a671-0687d80ce7cc" -- 0101KGunFound
local WINDOW_FLAG  = "b9af348e-455a-4f4c-a8c0-fbcb62eb8759" -- 0101KWindowOpened
local FLAG_HOLDER  = "GO_15d77ed32e94a855"
local FLAG_BLOCK   = "SCRIPT_BLOCK_13"    -- runs on the transition into Stormy Night
local FLAG_CHAPTER = "0201K Dark Night"

-- Each redirect rewrites the "next scene" variable that `block` publishes.
-- `from`/`to_name` are the scene labels as they appear in Game Scenes (BigFile
-- entry 298) and as DBH.Game.Flow.GetChapterId() reports them.
local REDIRECTS = {
  {
    block   = "SCRIPT_BLOCK_10",
    name    = "Hostage -> Partners",
    from    = "0101 Hostage",
    to      = "GO_48fad41b506f9882",
    to_name = "0201C Teammates",
  },
  {
    -- Mass Grave is written in exactly one place in the whole Storyboard map,
    -- and SCRIPT_BLOCK_17 has exactly one caller (SWITCH_5 Default, reached
    -- only through "Script Box_66"), so every retail route into From The Dead
    -- -- Broken or Fugitives, Connor won or lost, Kara alive or dead -- funnels
    -- through this node.
    block   = "SCRIPT_BLOCK_17",
    name    = "From The Dead -> Police Works",
    from    = "0301M Mass Grave",
    to      = "GO_3f387c3e637e8652",
    to_name = "0301C Police Works",
    -- SCRIPT_BLOCK_17 itself publishes #Chapter11 (From The Dead). Police Works
    -- is #Chapter12, so republish the rich presence that matches the target.
    rich_presence = "SCRIPT_BLOCK_159",
  },
}

-- Chapters that must never go live while this mod is active. If one does, the
-- redirect for it did not fire -- say so once instead of failing silently.
-- (Expected when the player deliberately replays a chapter from chapter select.)
local SKIPPED = {
  ["0101K Alice - Part 1 (Sav Shop)"]     = "The Opening",
  ["0101M The Painter - District"]        = "Shades of Color",
  ["0101M The Painter - District NO NPC"] = "Shades of Color",
  ["0102K Alice - Part 2 (Todd House)"]   = "A New Home",
  ["0102M The Painter - Carl House"]      = "The Painter",
  ["0301M Mass Grave"]                    = "From The Dead",
}

local state = {
  redirects     = 0,
  flag_writes   = 0,
  reassert_left = 0,   -- frames left in the post-transition flag re-assert
  last_chapter  = nil,
  warned        = {},
  unpatched     = {},  -- block key -> reason, so a missing node logs once
  template      = nil, -- last storyboard template table we patched
  repatches     = 0,   -- how many times the engine dropped our wrappers
}

-- ---------------------------------------------------------------------------
-- Helpers
-- ---------------------------------------------------------------------------

local function go_handle(name)
  local g = QDScript and QDScript[name]
  if type(g) == "table" then return g[""] end
  return nil
end

-- Human-readable name for the game object currently sitting in the next-scene
-- variable. Used by the chapter-change diagnostic so a stale or overwritten
-- value is obvious in the log instead of having to guess.
local function describe_handle(h)
  if h == nil then return "nil" end
  if h == go_handle(MASS_GRAVE_GO) then return "0301M Mass Grave" end
  for i = 1, #REDIRECTS do
    local r = REDIRECTS[i]
    if h == go_handle(r.to) then return r.to_name end
  end
  return "other(" .. tostring(h) .. ")"
end

local function var_svc()
  local c = QDScript and QDScript.GC_VARIABLE_CONTAINER
  if type(c) == "table" then return c[""] end
  return nil
end

-- Write both Kara flags through DBH.Game.Vars, then read them back. Returns
-- true only when both read back as boolean true.
local function write_flags(tag)
  local V = DBH.Game and DBH.Game.Vars
  if not V then
    say("SKIP: DBH.Game.Vars unavailable (" .. tostring(tag) .. ")")
    return false
  end
  local ok1, e1 = V.SetBool(GUN_FLAG, FLAG_HOLDER, true)
  local ok2, e2 = V.SetBool(WINDOW_FLAG, FLAG_HOLDER, true)
  local r1 = V.GetBool(GUN_FLAG, FLAG_HOLDER)
  local r2 = V.GetBool(WINDOW_FLAG, FLAG_HOLDER)
  local stuck = (r1 == true) and (r2 == true)
  state.flag_writes = state.flag_writes + 1
  say(string.format("SKIP: flags(%s) gun=%s win=%s read[gun=%s win=%s] stuck=%s%s%s",
    tostring(tag), tostring(ok1), tostring(ok2), tostring(r1), tostring(r2),
    tostring(stuck),
    ok1 and "" or (" e1=" .. tostring(e1)),
    ok2 and "" or (" e2=" .. tostring(e2))))
  return stuck
end

-- ---------------------------------------------------------------------------
-- Patching
-- ---------------------------------------------------------------------------

local function patch_redirect(nodes, r)
  local node = nodes[r.block]
  if type(node) ~= "table" then
    if state.unpatched[r.block] ~= "missing" then
      state.unpatched[r.block] = "missing"
      say("SKIP: " .. r.block .. " missing from Storyboard map (" .. r.name .. ")")
    end
    return false
  end
  if type(node.Run) ~= "function" then
    if state.unpatched[r.block] ~= "run" then
      state.unpatched[r.block] = "run"
      say("SKIP: " .. r.block .. ".Run is " .. type(node.Run) .. " (" .. r.name .. ")")
    end
    return false
  end
  if node.__skip_redirect then return true end -- already installed by any generation

  local orig = node.Run
  node.Run = function(self, instance)
    -- Let the original publish first, so any sibling work it does (chapter
    -- save, transition flag, rich presence) still happens, then override the
    -- destination. A fault in the original is contained here instead of
    -- unwinding into the engine's node runner; its return values are forwarded.
    local ok, r1, r2, r3 = pcall(orig, self, instance)
    if not ok then
      if state.unpatched[r.block] ~= "orig" then
        state.unpatched[r.block] = "orig"
        say("SKIP: " .. r.name .. " original Run failed: " .. tostring(r1))
      end
      return nil
    end

    local svc    = var_svc()
    local holder = QDScript and QDScript[HOLDER_GO]
    local target = go_handle(r.to)
    if not (svc and holder and target) then
      say("SKIP: " .. r.name .. " redirect skipped:"
        .. " svc=" .. tostring(svc ~= nil)
        .. " holder=" .. tostring(holder ~= nil)
        .. " target=" .. tostring(target ~= nil))
      return
    end

    local ctx = (instance and instance._context) or ""
    local ok, err = pcall(CppCall, svc, "SetVariableGameObject",
      NEXT_SCENE_VAR, target, holder[ctx])

    -- Read it back. SetVariableGameObject succeeding only proves the call did
    -- not throw, not that the container now holds the scene we asked for.
    local stored
    local rok, rv = pcall(CppCall, svc, "GetVariableGameObject", NEXT_SCENE_VAR, holder[ctx])
    if rok then stored = rv end
    local verified = (stored == target)

    if r.rich_presence then
      local rp = nodes[r.rich_presence]
      if type(rp) == "table" and type(rp.Run) == "function" then
        pcall(rp.Run, rp, instance)
      end
    end

    state.redirects = state.redirects + 1
    say(string.format("SKIP: %s -> %s (#%d ok=%s verified=%s%s)",
      r.name, r.to_name, state.redirects, tostring(ok), tostring(verified),
      ok and "" or (" err=" .. tostring(err))))
    return r1, r2, r3
  end
  node.__skip_redirect = r.name
  say("SKIP: patched " .. r.block .. " (" .. r.name .. ")")
  return true
end

local function patch_flags(T)
  local node = T.nodes and T.nodes[FLAG_BLOCK]
  if type(node) ~= "table" or type(node.Run) ~= "function" then
    if state.unpatched[FLAG_BLOCK] ~= "run" then
      state.unpatched[FLAG_BLOCK] = "run"
      say("SKIP: " .. FLAG_BLOCK .. " unavailable; Kara flags fall back to the"
        .. " chapter watch only")
    end
    return false
  end
  if node.__skip_flags then return true end

  local orig = node.Run
  node.Run = function(self, instance)
    local ok, r1, r2, r3 = pcall(orig, self, instance)
    if not ok then
      if state.unpatched[FLAG_BLOCK] ~= "orig" then
        state.unpatched[FLAG_BLOCK] = "orig"
        say("SKIP: original " .. FLAG_BLOCK .. " Run failed: " .. tostring(r1))
      end
      return nil
    end
    write_flags("stormy entry")
    state.reassert_left = 600
    return r1, r2, r3
  end
  node.__skip_flags = true
  say("SKIP: patched " .. FLAG_BLOCK .. " (Kara flags at Stormy Night)")
  return true
end

local function on_template(T, why)
  if type(T) ~= "table" then
    say("SKIP: template not a table (" .. tostring(why) .. ")")
    return false
  end
  local nodes = T.nodes
  if type(nodes) ~= "table" then
    say("SKIP: template has no nodes (" .. tostring(why) .. ")")
    return false
  end

  local installed = 0
  for i = 1, #REDIRECTS do
    if patch_redirect(nodes, REDIRECTS[i]) then installed = installed + 1 end
  end
  if patch_flags(T) then installed = installed + 1 end
  -- Only claim success once every target is in place, so a template that
  -- populates its nodes late still gets retried.
  return installed == #REDIRECTS + 1
end

-- Publish one entry point on _G so a hot reload never leaves the engine-side
-- wrapper pointing at a dead closure.
local M = { template_uuid = TEMPLATE_UUID, on_template = on_template }
_G.__skip_chapters = M

-- Lua 5.1 has no table.pack; the engine's constructors are forwarded whole so a
-- wrapper never swallows a second return value.
local function pack(...) return { n = select("#", ...), ... } end

local ct = QDR and QDR.Luna and QDR.Luna._create_template
if type(ct) == "function" and not _G.__skip_ct_wrapped then
  _G.__skip_ct_wrapped = true
  QDR.Luna._create_template = function(guid, runtime_id, name, tbl, ...)
    local ret = pack(ct(guid, runtime_id, name, tbl, ...))
    local S = _G.__skip_chapters
    if S and guid == S.template_uuid then
      pcall(S.on_template, tbl or QDR[guid], "create_template")
    end
    return unpack(ret, 1, ret.n)
  end
  say("SKIP: _create_template wrapper installed")
end

-- Instances may carry their own node table (the template's `nodes` is only the
-- definition). Patch each new storyboard instance as it is created so a fresh
-- instance never runs an unwrapped node.
local cti = QDR and QDR.Luna and QDR.Luna._create_template_instance
if type(cti) == "function" and not _G.__skip_cti_wrapped then
  _G.__skip_cti_wrapped = true
  QDR.Luna._create_template_instance = function(guid, ...)
    local ret = pack(cti(guid, ...))
    local inst = ret[1]
    if guid == TEMPLATE_UUID and type(inst) == "table"
        and type(inst.nodes) == "table" then
      local S = _G.__skip_chapters
      if S then pcall(S.on_template, inst, "instance") end
    end
    return unpack(ret, 1, ret.n)
  end
  say("SKIP: _create_template_instance wrapper installed")
end

if DBH.OnUnload then
  DBH.OnUnload(function()
    if _G.__skip_chapters == M then _G.__skip_chapters = nil end
  end)
end

-- ---------------------------------------------------------------------------
-- Frame loop
-- ---------------------------------------------------------------------------

local frame    = 0
local all_ok   = false
local inst_checked = false

DBH.OnFrame(function()
  frame = frame + 1
  if frame < 30 then return end

  local T = QDR and QDR[TEMPLATE_UUID]

  -- The engine rebuilds (and re-populates) the "Storyboard map" template when
  -- a chapter is entered. That drops every wrapper we installed, and the old
  -- `all_ok` latch then kept skipping re-patching forever -- which is exactly
  -- how From The Dead still loaded after The Interrogation. Never latch:
  -- verify the live node table every frame and re-install on the spot.
  -- on_template is idempotent (each node carries its own marker), so a healthy
  -- template costs three table lookups and a pcall.
  if type(T) == "table" and type(T.nodes) == "table" then
    if T ~= state.template then
      if state.template ~= nil then
        state.repatches = state.repatches + 1
        say(string.format(
          "SKIP: storyboard template replaced -- re-patching (#%d)", state.repatches))
      end
      state.template = T
    end
    local ok, done = pcall(on_template, T, "tick")
    all_ok = (ok and done == true)
  end

  -- Chapter watch: tripwire for anything that should have been skipped, plus
  -- a fallback that seeds the Kara flags the moment Stormy Night goes live,
  -- whatever route got here (storyboard, chapter select, save load).
  local flow = DBH.Game and DBH.Game.Flow
  local get_chapter = (flow and flow.GetChapterId) or (DBH.Game and DBH.Game.GetChapterId)
  if get_chapter then
    local ch = get_chapter()
    if ch ~= state.last_chapter then
      state.last_chapter = ch

      -- Report what the storyboard has parked in the next-scene variable. If a
      -- redirect fired but the value is Mass Grave again, something rewrote it
      -- afterwards; if it is Police Works and Mass Grave still loaded, the
      -- engine ignored the variable.
      local svc    = var_svc()
      local holder = QDScript and QDScript[HOLDER_GO]
      if svc and holder then
        local rok, stored = pcall(CppCall, svc, "GetVariableGameObject",
          NEXT_SCENE_VAR, holder[""])
        say(string.format("SKIP: chapter -> %s | next_scene=%s",
          tostring(ch), rok and describe_handle(stored) or "read-error"))
      end

      local skipped_name = ch and SKIPPED[ch]
      if skipped_name and not state.warned[ch] then
        state.warned[ch] = true
        say(string.format("SKIP: TRIPWIRE '%s' (%s) went live -- redirect did not"
          .. " fire (expected if replayed from chapter select)",
          tostring(ch), skipped_name))
      end

      if ch == FLAG_CHAPTER then
        write_flags("chapter enter")
        if state.reassert_left == 0 then state.reassert_left = 300 end
        say("SKIP: entered " .. FLAG_CHAPTER .. ", flags seeded")
      end
    end
  end

  -- GC_RESTORE_FROM_SAVE_CONTROLLER can swap the variable container, so keep
  -- rewriting the flags for ~10s after entering Stormy Night.
  if state.reassert_left > 0 then
    if state.reassert_left % 60 == 0 then
      write_flags("reassert " .. tostring(state.reassert_left))
    end
    state.reassert_left = state.reassert_left - 1
  end

  -- Prove that live instances resolve to the same patched node table.
  if not inst_checked and type(T) == "table" and type(T.instances) == "table" then
    local n, first = 0, nil
    for _, v in pairs(T.instances) do
      n = n + 1
      if not first then first = v end
    end
    if n > 0 then
      local probe = REDIRECTS[1].block
      local inode = type(first) == "table" and first.nodes and first.nodes[probe]
      local tpl   = T.nodes and T.nodes[probe]
      say(string.format("SKIP: instances=%d shared_node=%s run=%s",
        n, tostring(inode == tpl), tostring(inode and type(inode.Run))))
      if inode == tpl then inst_checked = true end
    end
  end

  if DBH.LogRate then
    DBH.LogRate("skip_status", 10000,
      "SKIP: status redirects=%d flag_writes=%d all_patched=%s repatches=%d chapter=%s",
      state.redirects, state.flag_writes, tostring(all_ok), state.repatches,
      tostring((function()
        local flow = DBH.Game and DBH.Game.Flow
        local fn = (flow and flow.GetChapterId) or (DBH.Game and DBH.Game.GetChapterId)
        return fn and fn() or nil
      end)()))
  end
end)
