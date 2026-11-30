-- mods/freecam.lua - detached developer free camera for Detroit: Become Human.
--
-- F5 detaches the camera from the gameplay camera and leaves it where it was.
-- The player keeps full control of the character, so keyboard flying plus
-- gamepad walking works with no input hook.
--
-- How it works (re-validated on every enable, never assumed):
--   * the retail build ships the developer free camera, but a constant-zero dev
--     flag makes the camera update restore the gameplay camera every frame.
--     Patching that one byte is what lets the free camera hold.
--   * the 4204 CAMERA_DIRECTOR owns a "FreeCam" node at +0x1F0. Enabling it
--     (+0x304), giving it full weight (+0x300) and telling it to keep its own
--     state (+0x321) makes the 0x70-byte camera state at +0x198 authoritative.
--     Only the 16 matrix floats are rewritten; fov, clip planes and the
--     refcounted modifier pointers after them stay as the engine captured them.
--   * the state is a row-vector affine matrix: rows 0..2 are the camera axes and
--     row 3 (floats 13,14,15) is the camera position. FUN_1409c41d0 clears the
--     fourth *column* (floats 4,8,12) every frame, so translation has to live in
--     row 3, added to the captured position.
--   * controller at node+0x80 must stay intact: its vtable+0x220 call is the
--     renderer submit bridge.
--
-- Binds live in mods/freecam.cfg (created on first run). F10 re-reads it.
--
-- mode = 'world'  (default): yaw/pitch rotation plus world-space movement
-- mode = 'simple' (debug): captured basis, position only

local TAG = 'FREECAM'
local CFG_NAME = 'freecam.cfg'

local log, flush = DBH.Log, DBH.LogFlush
local M = DBH.Mem
local I = DBH.Input

local RVA_DIR_VT = 0x1E55D60
local RVA_DEV_FLAG = 0x2A192B0
local CAL_MS = 1200 -- ms each self-test step is held
local LOG_MS = 2000 -- ms between periodic state lines
local SCAN_WINDOW = 0x800000 -- 8 MB fallback search around the wrapper

local DEV_FLAG = (M.At and M.At(RVA_DEV_FLAG)) or M.Add(M.Base(), RVA_DEV_FLAG)

local DEFAULTS = {
  toggle = 'F5',
  reload = 'F10',
  forward = 'NUMPAD8',
  back = 'NUMPAD2',
  left = 'NUMPAD4',
  right = 'NUMPAD6',
  up = 'NUMPAD9',
  down = 'NUMPAD3',
  yaw_left = 'Q',
  yaw_right = 'E',
  pitch_up = 'R',
  pitch_down = 'F',
  fast_key = 'LSHIFT',
  speed = 10.0,
  fast_speed = 30.0,
  turn_speed = 90.0,
  calibrate = false,
  mode = 'world',
  freeze = 'F4',
}

local HEADER = [[
# freecam.cfg - Detroit: Become Human detached free camera
#
# Edit any value, then press F10 in game to reload.
#
# Key names: F1..F12, NUMPAD0..NUMPAD9, PAGEUP, PAGEDOWN, HOME, END, INSERT,
# DELETE, UP, DOWN, LEFT, RIGHT, SPACE, TAB, SHIFT, LSHIFT, CTRL, ALT,
# MOUSE1..MOUSE5, one letter A..Z, or a raw virtual-key number.
#
# speed       units per second of flight
# fast_speed  units per second with fast_key held
# turn_speed  degrees per second on the yaw/pitch keys
# calibrate   yes or no: short labelled self-test on enable
# mode        world (yaw/pitch + world movement) or simple (fixed basis, position only)
#
# NumLock ON + Shift makes Windows report the numpad as navigation keys.
# Fly with NumLock off, or use the arrow/Home/PageUp/PageDown keys instead.
]]

local cfg = {}
local BOUND = {}
-- Twin/owner resolution is fixed for a given config: cache it so held() does
-- not run string.upper() and I.Twin() ten times a frame. Cleared on reload.
local held_cache = {}
local KEY_FIELDS = {
  'toggle', 'reload', 'forward', 'back', 'left', 'right', 'up', 'down',
  'yaw_left', 'yaw_right', 'pitch_up', 'pitch_down', 'fast_key',
}

local function rebuild_bound()
  BOUND = {}
  held_cache = {}
  for _, field in ipairs(KEY_FIELDS) do
    local v = cfg[field]
    if type(v) == 'string' and v ~= '' then BOUND[v:upper()] = field end
  end
end

local function load_cfg()
  local existed, used, seen
  cfg, existed, used, seen = DBH.Config.Load(CFG_NAME, DEFAULTS, HEADER)
  rebuild_bound()
  log(string.format('%s cfg %s (%s of %s keys)', TAG,
    existed and 'loaded' or 'created', tostring(used or 0), tostring(seen or 0)))
end

-- A bind also accepts its Windows numpad/navigation twin, unless that twin is
-- bound to a different action: one physical key must never fire two of them.
local function held(name)
  if type(name) ~= 'string' then return false end
  if I.IsKeyDown(name) then return true end
  local c = held_cache[name]
  if c == nil then
    local alt = I.Twin(name)
    local mine = name:upper()
    -- A bind also accepts its Windows twin unless that twin is bound to a
    -- different action: one physical key must never fire two of them.
    local usable = alt ~= nil and (BOUND[alt] == nil or BOUND[alt] == BOUND[mine])
    c = { alt = alt, usable = usable }
    held_cache[name] = c
  end
  if not c.usable then return false end
  return I.IsKeyDown(c.alt)
end

-- ---------------------------------------------------------------- discovery

local function u32(p, off)
  return M.ReadU32(M.Add(p, off))
end

local function valid_director(cand)
  if not cand or not M.Valid(cand, 0x320) then return nil end
  local node = M.ReadU64At(cand, 0x1F0)
  if not node or not M.Valid(node, 0x328) then return nil end
  local inside = M.Diff(node, cand)
  if inside and inside > 0 and inside < 0x1620 then return nil end
  local parent = M.ReadU64At(node, 0x70)
  local prod = M.ReadU64At(cand, 0x1E8)
  if not parent or not prod or M.Diff(parent, prod) ~= 0 then return nil end
  local b1 = u32(cand, 0x1B0)
  if b1 ~= 1 and b1 ~= 0 then return nil end
  return node
end

local function scan_level(root, depth)
  if depth <= 0 then return nil end
  for off = 0, 0x100, 8 do
    local p = M.ReadU64At(root, off)
    if p then
      local node = valid_director(p)
      if node then return p, node end
      if depth > 1 then
        local d, n = scan_level(p, depth - 1)
        if d then return d, n end
      end
    end
  end
  return nil
end

local function discover()
  local cached = DBH._fc_dir
  if cached then
    local node = valid_director(cached)
    if node then return cached, node, 'cached' end
    DBH._fc_dir = nil
  end

  local svc = QDScript.GC_VARIABLE_CONTAINER['']
  local root = QDScript.GO_4d4a19cbbd3d106e['']
  local ok, view = pcall(CppCall, svc, 'GetVariableComInstance',
    '3980c151-6b07-4f42-b70e-70c1e167a021', root)
  if not ok or not view then return nil end
  local okd, dir = pcall(function() return view:GetCameraDirector(1) end)
  if not okd or not dir then return nil end

  local w = M.Ptr(dir)
  if not w then return nil end
  local payload = M.ReadU64At(w, 0x30)
  if payload then
    local node = valid_director(payload)
    if node then
      DBH._fc_dir = payload
      return payload, node, 'payload'
    end
    local d, n = scan_level(payload, 2)
    if d then
      DBH._fc_dir = d
      return d, n, 'payload+'
    end
    -- Last resort: a bounded search for the director vtable in the heap region
    -- around the wrapper, so a layout change costs one bounded pass instead of
    -- the whole address space.
    if M.ScanQword and M.At then
      local vt = M.At(RVA_DIR_VT)
      local hit = vt and M.ScanQword(M.Add(payload, -SCAN_WINDOW / 2), SCAN_WINDOW, vt)
      if hit then
        node = valid_director(hit)
        if node then
          DBH._fc_dir = hit
          return hit, node, 'scan'
        end
      end
    end
  end
  log(TAG .. ' director not found')
  return nil
end

-- ---------------------------------------------------------------- state math

local active = false
local node
local R0 = {} -- captured 16 floats from node+0x198
local yaw, pitch = 0, 0
local t = { 0, 0, 0 }
local calib_next, calib_phase = 0, 99
local frozen = false
-- Director/dev fields captured on enable, so disable restores what was there
-- instead of assuming the engine's defaults.
local orig_300, orig_304, orig_321, orig_dev

-- Persistent scratch: no table is allocated per frame.
local ROW = { { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 } }
local OUT = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }

local function now_ms()
  local f = DBH.Perf and DBH.Perf.GetTimeMs
  if f then
    local v = f()
    if type(v) == 'number' then return v end
  end
  return (DBH._frame or 0) * (1000 / 60)
end

-- Frame length measured by the bridge (DBH.Perf), fallback 1/60, clamped so a
-- loading hitch cannot teleport the camera.
local function frame_dt()
  if frozen then return 1 / 60 end
  local ms = DBH.Perf and DBH.Perf.GetFrameTimeMs and DBH.Perf.GetFrameTimeMs()
  if type(ms) ~= 'number' or ms <= 0 then return 1 / 60 end
  if ms < 1 then ms = 1 elseif ms > 250 then ms = 250 end
  return ms / 1000
end

-- Q = Ry(yaw) * Rx(pitch), applied to each captured basis row into ROW.
local function update_rows()
  local cy, sy = math.cos(yaw), math.sin(yaw)
  local cp, sp = math.cos(pitch), math.sin(pitch)
  local a11, a12, a13 = cy, sy * sp, sy * cp
  local a21, a22, a23 = 0, cp, -sp
  local a31, a32, a33 = -sy, cy * sp, cy * cp
  for i = 0, 2 do
    local o = i * 4 + 1
    local x, y, z = R0[o], R0[o + 1], R0[o + 2]
    local row = ROW[i + 1]
    row[1] = a11 * x + a12 * y + a13 * z
    row[2] = a21 * x + a22 * y + a23 * z
    row[3] = a31 * x + a32 * y + a33 * z
  end
end

local function apply_dir(row, step)
  t[1] = t[1] + row[1] * step
  t[2] = t[2] + row[2] * step
  t[3] = t[3] + row[3] * step
end

-- Write ROW (axes) plus the captured position shifted by t (row 3).
local function write_state()
  for i = 0, 2 do
    local o = i * 4 + 1
    local row = ROW[i + 1]
    OUT[o], OUT[o + 1], OUT[o + 2], OUT[o + 3] = row[1], row[2], row[3], 0
  end
  OUT[13] = R0[13] + t[1]
  OUT[14] = R0[14] + t[2]
  OUT[15] = R0[15] + t[3]
  OUT[16] = R0[16]
  return M.WriteMat4(M.Add(node, 0x198), OUT)
end

-- Position (row 3) and the fourth column, for verification.
local function read_translation()
  -- ReadF32s returns its floats as multiple values, not a table; the table
  -- constructor collects them into one array. Called once per frame from
  -- update(); the small allocation is negligible and the values feed the
  -- throttled status line.
  local s = { M.ReadF32s(M.Add(node, 0x198), 16) }
  if s[1] == nil then return nil end
  return s[13], s[14], s[15], s[4], s[8], s[12]
end

-- ---------------------------------------------------------------- enable/off

local function disable(reason)
  if not active then return end
  active = false
  local ok = nil
  if node then
    if orig_304 ~= nil then ok = M.WriteU8(M.Add(node, 0x304), orig_304) end
    if orig_300 ~= nil then M.WriteF32(M.Add(node, 0x300), orig_300) end
    if orig_321 ~= nil then M.WriteU8(M.Add(node, 0x321), orig_321) end
  end
  if orig_dev ~= nil then M.WriteU8(DEV_FLAG, orig_dev) end
  orig_300, orig_304, orig_321, orig_dev = nil, nil, nil, nil
  log(TAG .. ' off (' .. tostring(reason) .. ') node=' .. tostring(ok))
  if flush then flush() end
end

local function enable()
  local d, n, how = discover()
  if not d then
    log(TAG .. ' enable refused: director not found')
    return
  end
  -- ReadF32s returns its floats as multiple values; collect them in one table.
  local s = { M.ReadF32s(M.Add(n, 0x198), 16) }
  if s[1] == nil then
    log(TAG .. ' enable refused: state unreadable')
    return
  end
  node = n
  -- Remember what enable is about to overwrite; disable/unload restore it.
  orig_300 = M.ReadF32(M.Add(node, 0x300))
  orig_304 = M.ReadU8(M.Add(node, 0x304))
  orig_321 = M.ReadU8(M.Add(node, 0x321))
  orig_dev = M.ReadU8(DEV_FLAG)
  for i = 1, 16 do R0[i] = s[i] end
  yaw, pitch = 0, 0
  t = { 0, 0, 0 }
  log(string.format('%s capture r0=(%.3f,%.3f,%.3f) r1=(%.3f,%.3f,%.3f) r2=(%.3f,%.3f,%.3f) p=(%.3f,%.3f,%.3f,%.3f)',
    TAG, R0[1], R0[2], R0[3], R0[5], R0[6], R0[7], R0[9], R0[10], R0[11],
    R0[13], R0[14], R0[15], R0[16]))

  M.WriteU8(DEV_FLAG, 1)
  M.WriteF32(M.Add(node, 0x300), 1.0)
  M.WriteU8(M.Add(node, 0x321), 1)
  M.WriteU8(M.Add(node, 0x304), 1)
  active = true

  local numlock = I.NumLock and I.NumLock() or false
  log(string.format('%s on (%s) mode=%s speed=%.1f turn=%.0f dt=%.1fms numlock=%s',
    TAG, how, cfg.mode, cfg.speed, cfg.turn_speed, frame_dt() * 1000,
    numlock and 'on' or 'off'))
  if numlock then
    log(TAG .. ' hint: NumLock is on, so Shift turns the numpad into arrow keys')
  end
  if flush then flush() end

  if cfg.calibrate then
    calib_phase = 0
    calib_next = now_ms() + CAL_MS
  end
end

-- ------------------------------------------------------------------- update

local function calibrate(now)
  if calib_phase > 4 then
    t = { 0, 0, 0 }
    yaw, pitch = 0, 0
    calib_phase = 99
    return
  end
  local amp = 10.0
  if calib_phase == 0 then log(TAG .. ' CAL t.x=+' .. amp) t = { amp, 0, 0 } end
  if calib_phase == 1 then log(TAG .. ' CAL t.y=+' .. amp) t = { 0, amp, 0 } end
  if calib_phase == 2 then log(TAG .. ' CAL t.z=+' .. amp) t = { 0, 0, amp } end
  if calib_phase == 3 then log(TAG .. ' CAL yaw=+30') t = { 0, 0, 0 } yaw = math.rad(30) end
  if calib_phase == 4 then log(TAG .. ' CAL reset') t = { 0, 0, 0 } yaw, pitch = 0, 0 end
  calib_phase = calib_phase + 1
  calib_next = now + CAL_MS
  if flush then flush() end
end

local function fmt2(x) return x and string.format('%.2f', x) or 'nil' end

local function update()
  local dt = frame_dt()
  local px, py, pz, cx, cy, cz = read_translation()

  if calib_phase <= 4 then
    local now = now_ms()
    if now >= calib_next then calibrate(now) end
    update_rows()
    write_state()
    return
  end

  if cfg.mode ~= 'simple' then
    local turn = math.rad(cfg.turn_speed) * dt
    if held(cfg.yaw_left) then yaw = yaw + turn end
    if held(cfg.yaw_right) then yaw = yaw - turn end
    if held(cfg.pitch_up) then pitch = pitch - turn end
    if held(cfg.pitch_down) then pitch = pitch + turn end
    local lim = math.rad(85)
    if pitch > lim then pitch = lim elseif pitch < -lim then pitch = -lim end
  end

  update_rows()

  local speed = cfg.speed
  if held(cfg.fast_key) then speed = cfg.fast_speed end
  local step = speed * dt
  local moving = ''
  -- Row 2 points away from the view direction in this row-vector convention,
  -- so "forward" subtracts it.
  if held(cfg.forward) then apply_dir(ROW[3], -step) moving = moving .. 'F' end
  if held(cfg.back) then apply_dir(ROW[3], step) moving = moving .. 'B' end
  if held(cfg.right) then apply_dir(ROW[1], step) moving = moving .. 'R' end
  if held(cfg.left) then apply_dir(ROW[1], -step) moving = moving .. 'L' end
  if held(cfg.up) then apply_dir(ROW[2], step) moving = moving .. 'U' end
  if held(cfg.down) then apply_dir(ROW[2], -step) moving = moving .. 'D' end

  if not write_state() then
    log(TAG .. ' write failed, disabling')
    disable('write failed')
    return
  end

  -- Read at the top of the frame: this is what the engine kept from the last
  -- write, so a mismatch against t is the interesting case.
  if DBH.LogRate('freecam', LOG_MS,
      '%s yaw=%.0f pitch=%.0f t=(%.2f,%.2f,%.2f) pos=(%s,%s,%s) col4=(%s,%s,%s) spd=%.0f dt=%.1fms keys=%s',
      TAG, math.deg(yaw), math.deg(pitch), t[1], t[2], t[3],
      fmt2(px), fmt2(py), fmt2(pz), fmt2(cx), fmt2(cy), fmt2(cz),
      speed, dt * 1000, moving ~= '' and moving or '-') then
    if flush then flush() end
  end
end

-- ---------------------------------------------------------------- lifecycle

-- Teardown the loader owns: hot reload and mods\disabled both drop this chunk
-- and every function in it, so undoing the patch has to live in DBH.OnUnload.
DBH.OnUnload(function()
  disable('unload')
  log(TAG .. ' unloaded, camera restored')
end)

load_cfg()

if DBH.Game and DBH.Game.OnEvent then
  DBH.Game.OnEvent(function(ev)
    if ev.type == 'scene_start' or ev.type == 'scene_end' then
      if active then disable(ev.type) end
      DBH._fc_dir = nil
      node = nil
    end
  end)
end

DBH.OnFrame(function()
  if DBH._booting then return end

  if I.WasPressed(cfg.reload) then
    load_cfg()
    log(TAG .. ' cfg reloaded')
    if flush then flush() end
  end
  if I.WasPressed(cfg.toggle) then
    if active then disable('toggle') else enable() end
  end
  if I.WasPressed(cfg.freeze) then
    frozen = not frozen
    local ok, res = pcall(function()
      local GO_PAUSE = QDScript and QDScript.GO_b31ecf7d661f93b0 and QDScript.GO_b31ecf7d661f93b0['']
      if not GO_PAUSE then return nil end
      local ci = CppCall(GO_PAUSE, 'GetCI')
      if not ci then return nil end
      if frozen then
        ci:PauseGame()
        local tel = (QDScript and QDScript.GS_TELEMETRY and QDScript.GS_TELEMETRY['']) or nil
        if tel then CppCall(tel, 'PauseStart') end
        return 'pause'
      else
        ci:ResumeGame()
        local tel = (QDScript and QDScript.GS_TELEMETRY and QDScript.GS_TELEMETRY['']) or nil
        if tel then CppCall(tel, 'PauseEnd') end
        return 'resume'
      end
    end)
    log(string.format('%s freeze=%s ok=%s res=%s', TAG, tostring(frozen), tostring(ok), tostring(res)))
    if flush then flush() end
  end
  if active then update() end
end)

log(TAG .. ' loaded; ' .. cfg.toggle .. ' toggles, ' .. cfg.reload .. ' reloads cfg, cfg ' .. CFG_NAME)
