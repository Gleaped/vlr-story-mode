-- Mock of the game's script tables, following the structure of the real ones.
MES, NOVEL = {TEXT = {SPEED = 0}}, {TEXT = {SPEED = 0}}
PASSWORD = setmetatable({}, {__index = function() return {{1,2,1,3,1,1,4,1,1}, {1,1,4,1,2,1,1,3,1}} end})
escape = {exist = false, log = {}}
SKIP_MODE = 1
local events = {}
local function event(s) print("event: " .. s) end
GAME = {in_novel = false, skip_enable = false, skip_enable_override = true}
novel = {}
function novel.setSkipMode(v)
  if v ~= nil and v ~= SKIP_MODE then SKIP_MODE = v; event("skip mode " .. v) end
  MES.TEXT.SPEED = 50; NOVEL.TEXT.SPEED = 50 end
SHUTTER = {exist = false}
thread = {yield = coroutine.yield}
function wait(frames) for _ = 1, frames do coroutine.yield() end end
local maps = {}  -- Loaded late, like in the game.
function maps.create(kind, places, zoom)
  local bg = {}
  function bg:onSet() end
  function bg:last_frame() event("map: walk done") end
  function bg:proc() wait(200); self.tt:resume() end
  return bg
end
local function walk(zoom)
  local bg, over, frames = map.create(1, {"A", "B"}, zoom), false, 0
  bg.tt = {resume = function() over = true end}
  local co = coroutine.create(function() bg.proc(bg) end)
  while not over do assert(coroutine.resume(co)); coroutine.yield(); frames = frames + 1 end
  event("map took " .. (frames > 100 and "long" or "a moment"))
end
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
function start.title(kind)
  event("title " .. kind)
  rawset(_G, "map", maps)
  perms[maps.create] = "map.create"
end
perms = {[novel.setSkipMode] = "novel.setSkipMode", [start.title] = "start.title"}
-- Same rule as the game's strict.lua.
setmetatable(_G, {
  __newindex = function(t, n, v)
    local w = debug.getinfo(2, "S").what
    if w ~= "main" and w ~= "C" then error("assign to undeclared variable '" .. n .. "'", 2) end
    rawset(t, n, v)
  end,
  __index = function(_, n) error("variable '" .. n .. "' is not declared", 2) end})
-- Follows minigame_sub in the game's base.lua: the buttons are local, a puzzle is
-- a module, and the back button asks its is_success for the result.
local minigame_button
function minigame_button_disable()
  if minigame_button ~= nil then minigame_button.focus = false end
end
function minigame(name)
  rawset(_G, name, setmetatable({}, {__index = _G}))
  minigame_button = {back = {enable = false}}
  event("puzzle " .. name)
  for _ = 1, 20 do coroutine.yield() end  -- Introduction: the buttons don't work yet.
  minigame_button.back.enable = true
  while not minigame_button.back.touch do coroutine.yield() end
  local result = -1
  local done = rawget(rawget(_G, name), "is_success")
  if done ~= nil then result = done() end
  minigame_button = nil
  rawset(_G, name, nil)
  event("puzzle " .. name .. " returned " .. tostring(result))
  return result
end
storehouse = {calendershelf = {shelfred = 1, shelfblue = 0, shelfgreen = 0, shelfyellow = 1, shelfpurple = 1}}
local script = coroutine.create(function()
  for _ = 1, 100 do coroutine.yield() end
  novel.setSkipMode(); event("speed after skip mode " .. MES.TEXT.SPEED)
  start.title(0); start.title(0)
  wait(30); walk(nil); walk(false)
  GAME.in_novel, GAME.novel_script = true, "one"
  wait(20); event("unseen scene, skip mode " .. SKIP_MODE)
  GAME.skip_enable = true; wait(20); novel.setSkipMode(1); wait(20)
  GAME.novel_script = "two"; wait(20); GAME.skip_enable = false; wait(20)
  GAME.in_novel = false
  escape.exist, escape.room_name = true, "ab_room"
  table.insert(escape.log, 1, "[TOUCH] door")
  while true do
    local f = io.open("room.txt")  -- A test can move us to another room.
    if f then escape.room_name = f:read("*l") or escape.room_name; f:close() end
    f = io.open("puzzle.txt")  -- Or open a puzzle.
    if f then
      local name = f:read("*l"); f:close(); os.remove("puzzle.txt")
      if name then
        local result = minigame(name)
        local shelf = storehouse.calendershelf
        if name == "mgstshelfbutton" and result == 2 then shelf.shelfblue = 1 end
        if name == "mgstshelfbutton" and result == 3 then shelf.shelfgreen = 1 end
      end
    end
    coroutine.yield()
  end
end)
local last
function frame(i)
  local ok, err = coroutine.resume(script)
  if not ok then error(err) end
  if MES.TEXT.SPEED ~= last then last = MES.TEXT.SPEED; event("speed " .. last .. " at frame " .. i) end
end
