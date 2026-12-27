-- Runs inside the game about 20 times a second. The plugin puts
-- "local DELAY, SLOT = <n>, <n>" in front of this file.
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

local mod = global("VLRSM")
if mod == nil then
  local start, novel, save = global("start"), global("novel"), global("save")
  if not (start and start.title and novel and novel.setSkipMode and save and save.load) then
    return "loading"
  end
  mod = {delay = DELAY, slot = SLOT}
  rawset(_G, "VLRSM", mod)

  -- The game resets the text speed every time this runs.
  local set_skip_mode = novel.setSkipMode
  novel.setSkipMode = function(mode)
    set_skip_mode(mode)
    set_delay(mod.delay)
  end

  local title = start.title
  start.title = function(kind)
    local slot = mod.slot
    mod.slot = 0
    if kind == 0 and slot > 0 then load_slot(slot) end
    return title(kind)
  end
  return "installed"
end

if mod.delay ~= DELAY then
  mod.delay = DELAY
  set_delay(DELAY)
end

local escape = global("escape")
if escape == nil or escape.exist ~= true or escape.room_name == nil then return "story" end
local room, codes = escape.room_name, global("PASSWORD")[escape.room_name]
return "room|" .. room .. "|" .. table.concat(codes[1]) .. "|" .. table.concat(codes[2]) ..
       "|" .. table.concat(escape.log or {}, ";")
