-- Mock of the game's script tables, following the structure of the real ones.
MES, NOVEL = {TEXT = {SPEED = 0}}, {TEXT = {SPEED = 0}}
PASSWORD = setmetatable({}, {__index = function() return {{1,2,1,3,1,1,4,1,1}, {1,1,4,1,2,1,1,3,1}} end})
escape = {exist = false, log = {}}
SKIP_MODE = 1
local events = {}
local function event(s) print("event: " .. s) end
novel = {}
function novel.setSkipMode() MES.TEXT.SPEED = 50; NOVEL.TEXT.SPEED = 50 end
save = setmetatable({}, {__index = _G})
function certify() event("asked the player"); return 1 end
save.Page = function(base) return {onFrame = function() end} end
function save.load()
  local base, callback = {data = {}, RETURN = {}}, nil
  for i = 1, 3 do
    base.data[i] = {data_exist = i ~= 1, id = i}
    base.data[i].onClick = function(self) callback = self.id end
  end
  base.page = save.Page(base)
  while true do
    base.page:onFrame()
    if callback then
      if save.certify() == 0 then event("loaded slot " .. callback); return end
      callback = nil
    end
    if base.RETURN.click then event("load screen closed"); return end
    coroutine.yield()
  end
end
start = {}
function start.title(kind) event("title " .. kind) end
-- Same rule as the game's strict.lua.
setmetatable(_G, {
  __newindex = function(t, n, v)
    local w = debug.getinfo(2, "S").what
    if w ~= "main" and w ~= "C" then error("assign to undeclared variable '" .. n .. "'", 2) end
    rawset(t, n, v)
  end,
  __index = function(_, n) error("variable '" .. n .. "' is not declared", 2) end})
local script = coroutine.create(function()
  for _ = 1, 100 do coroutine.yield() end
  novel.setSkipMode(); event("speed after skip mode " .. MES.TEXT.SPEED)
  start.title(0); start.title(0)
  escape.exist, escape.room_name = true, "ab_room"
  table.insert(escape.log, 1, "[TOUCH] door")
  while true do
    local f = io.open("room.txt")  -- A test can move us to another room.
    if f then escape.room_name = f:read("*l") or escape.room_name; f:close() end
    coroutine.yield()
  end
end)
local last
function frame(i)
  local ok, err = coroutine.resume(script)
  if not ok then error(err) end
  if MES.TEXT.SPEED ~= last then last = MES.TEXT.SPEED; event("speed " .. last .. " at frame " .. i) end
end
