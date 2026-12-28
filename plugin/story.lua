-- Runs inside the game about 20 times a second. The plugin puts
-- "local DELAY, SLOT, SOLVE, MAPS, SEEN = <five numbers>" in front of this file.
-- Returns one line of state for the launcher.
--
-- strict.lua raises errors on undeclared globals, so look them up with rawget.
-- VLRSM must hold only plain values: the game's saves can include any function
-- reachable from a global.
local function global(name) return rawget(_G, name) end

local function set_delay(ms)
  for _, name in ipairs({"MES", "NOVEL"}) do
    local box = global(name)
    if box ~= nil and box.TEXT ~= nil then box.TEXT.SPEED = ms end
  end
end

-- Puts our function in place of one of the game's. Saves store the game's
-- functions by name, through `perms`; ours must be stored under the same name.
-- Without a name to store ours under, the game's own stays.
local function replace(box, key, ours)
  local names = global("perms")
  if names ~= nil then
    if names[box[key]] == nil then return false end
    names[ours] = names[box[key]]
  end
  box[key] = ours
  return true
end

-- Uses the game's own load screen: picks the slot and answers "yes".
local function load_slot(slot)
  local save = global("save")
  local make_page = save.Page
  save.Page = function(base)
    save.Page = make_page
    local page = make_page(base)
    local on_frame = page.onFrame
    page.onFrame = function(self)
      page.onFrame = on_frame
      on_frame(self)
      local panel = base.data[slot]
      if panel ~= nil and panel.data_exist == true then
        save.certify = function()
          save.certify = nil
          return 0
        end
        panel:onClick()
      else
        base.RETURN.click = true
      end
    end
    return page
  end
  save.load()
end

-- Room puzzles by script name, with how many answers each has. With two, 1 leads
-- to the exit and 2 to the file. "boxes" gives 1 to 5 for a box each and 6 for
-- the file. Votes, story choices and optional toys are left out on purpose.
local PUZZLES = {
  mgabsafetybox = 2, mbbitouch = 2, mgchpclogin = 2, mgdadice1 = 2, mgdecheck = 2, mgdiscan = 2,
  mgdishelf = 2, mgfiabgame = 2, mggaeye = 2, mgmoscreen = 2, mgredarts1 = 2, mgtrmoniter = 2,
  mgabslide = 1, mgcaposter = 1, mgchcard = 1, mgchdoor2 = 1, mgchpazzle = 1, mgco3d = 1,
  mgcolocker1 = 1, mgcolocker2 = 1, mgcopipeline = 1, mgdacylinder = 1, mgdedoor1 = 1, mgdelift = 1,
  mgdipicture = 1, mgfidice2 = 1, mgfilightsout = 1, mggapc = 1, mggavoltage = 1, mgladna = 1,
  mglamedium = 1, mglapipeline = 1, mgloclock = 1, mgmolightsout1 = 1, mgmolightsout2 = 1,
  mgmopclogin = 1, mgmosandglass = 1, mgrebilliards = 1, mgredarts2 = 1, mgstmajornutrient = 1,
  mgstslideice = 1, mgtraquarium = 1, mgtrhitandblow = 1, mgcalocker = 1,
  mgstshelfbutton = "boxes",
}

-- The puzzle on screen that can be solved now: its script, the game's own back
-- button, and the kind from PUZZLES.
local function open_puzzle()
  -- The layer holding the puzzle's buttons is local to base.lua; this function uses it.
  local user = global("minigame_button_disable")
  if user == nil then return end
  local _, buttons = debug.getupvalue(user, 1)
  if buttons == nil or buttons.focus == false or buttons.back == nil or buttons.back.enable ~= true then return end
  for name, kind in pairs(PUZZLES) do
    local script = global(name)
    if script ~= nil then
      -- The lockers share a script, but only this one has two answers.
      if name == "mgcalocker" and global("escape").log[1] == "[TOUCH] caLOCKER00" then kind = 2 end
      return script, buttons.back, kind
    end
  end
end

-- The next closed box in the Pantry, or nil.
local function next_box(room)
  local shelf = global(room).calendershelf
  for i, color in ipairs({"red", "blue", "green", "yellow", "purple"}) do
    if shelf["shelf" .. color] == 0 then return i end
  end
end

-- Leaves the puzzle through its back button. On the way out the game asks the
-- puzzle's is_success, if it has one, for the result.
local function solve(script, back, answer)
  rawset(script, "is_success", function() return answer end)
  back.touch = true
end

-- Shows a map with the walk already done, for a moment instead of several seconds.
-- `create` returns at once, so a save never contains it half finished.
local function shorten_maps(mod)
  local map = global("map")
  if map == nil or map.create == nil then return end
  local create = map.create
  if debug.getinfo(create, "S").source == debug.getinfo(1, "S").source then return end
  replace(map, "create", function(kind, places, zoom)
    local bg = create(kind, places, zoom)
    if mod.maps == 1 and zoom == nil then
      bg.proc = function()
        bg:onSet(0)
        while SHUTTER.exist == true do thread.yield() end
        bg:last_frame()
        wait(25)
        bg.tt:resume()
      end
    end
    return bg
  end)
end

local mod = global("VLRSM")
if mod == nil then
  local start, novel, save = global("start"), global("novel"), global("save")
  if not (start and start.title and novel and novel.setSkipMode and save and save.load) then
    return "loading"
  end
  mod = {delay = DELAY, slot = SLOT, maps = MAPS, seen = false}
  rawset(_G, "VLRSM", mod)

  -- The game resets the text speed every time this runs.
  local set_skip_mode = novel.setSkipMode
  replace(novel, "setSkipMode", function(mode)
    set_skip_mode(mode)
    set_delay(mod.delay)
  end)

  local title = start.title
  replace(start, "title", function(kind)
    local slot = mod.slot
    mod.slot = 0
    if kind == 0 and slot > 0 then load_slot(slot) end
    return title(kind)
  end)
  return "installed"
end
mod.maps = MAPS
shorten_maps(mod)  -- Every time, because the game loads its map script later than the rest.

-- The game's own fast-forward, started for the player. The game says where it is
-- allowed; where it isn't, it stops again. Turning it off by hand counts until the next scene.
local game = global("GAME")
if game ~= nil and game.in_novel ~= nil then
  local allowed = game.in_novel == true and game.skip_enable == true and game.skip_enable_override ~= false
  local scene = game.novel_script
  if SEEN == 1 and allowed and mod.seen ~= scene and SKIP_MODE == 1 then
    mod.seen = scene
    novel.setSkipMode(3)
  elseif SEEN == 1 and not allowed and mod.seen and SKIP_MODE == 3 then
    novel.setSkipMode(1)
  end
  if not allowed then mod.seen = false end
end

if mod.delay ~= DELAY then
  mod.delay = DELAY
  set_delay(DELAY)
end

local escape = global("escape")
if escape == nil or escape.exist ~= true or escape.room_name == nil then return "story" end
local room, codes = escape.room_name, global("PASSWORD")[escape.room_name]

local ok, script, back, kind = pcall(open_puzzle)
if not ok then script, kind = nil, "failed: " .. tostring(script) end  -- The guide works without it.
local box = kind == "boxes" and next_box(room)
if kind == "boxes" and not box then kind = "file" end
if script ~= nil and SOLVE > 0 then
  if kind == "boxes" or kind == "file" then
    if SOLVE == 2 then solve(script, back, 6) elseif box then solve(script, back, box) end
  elseif SOLVE <= kind then
    solve(script, back, SOLVE)
  end
  kind = nil
end
return "room|" .. room .. "|" .. table.concat(codes[1]) .. "|" .. table.concat(codes[2]) ..
       "|" .. (kind or "") .. "|" .. table.concat(escape.log or {}, ";")
