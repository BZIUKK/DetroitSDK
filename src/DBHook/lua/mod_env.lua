local f = ...
local env = setmetatable({}, { __index = _G })
env._G = env
local cppclear, cppfaulted = DBH._cpp_clear, DBH._cpp_faulted
local real_call = _G.CppCall
-- Pack with an explicit count so trailing/middle nils in a multi-return
-- survive the round-trip; `{ real_call(...) }` would collapse them.
local function pack(...) return { n = select('#', ...), ... } end
env.CppCall = function(...)
  cppclear()
  local r = pack(real_call(...))
  if cppfaulted() then cppclear()
    error('DBH: CppCall faulted inside the engine', 2)
  end
  return unpack(r, 1, r.n)
end
setfenv(f, env)
return f()
