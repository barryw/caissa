-- Plays a log of mm5.c to MAME's Mephisto MM V: the same keys and pieces at the same cycles, and writes what its display
-- then shows. MM5_LOG is the log, MM5_SHOWN the file to write, in the same form. mame_mm5.py runs it and compares.
-- MAME takes a change of its ports only once a frame. So what a hand does is put in where the program reads it.
local HZ = 4915200
local todo, last, at = {}, 0, 1
for line in io.lines(os.getenv("MM5_LOG")) do
  local kind, cycle, a, b = line:match("^(%a+) (%d+) (%w+) ?(%d*)")
  last = tonumber(cycle)
  if kind ~= "show" then todo[#todo + 1] = { kind, last, tonumber(a), tonumber(b) } end
end
local shown = assert(io.open(os.getenv("MM5_SHOWN"), "w"))
local ranks, keys = { [0] = 255, 255, 0, 0, 0, 0, 255, 255 }, { [0] = 0, 0 }
local mux, row, shift, written, bytes, logged, over = 255, 0, 0, 0, 0, 0, false

local function now()
  local cycle = manager.machine.time:as_ticks(HZ)
  while todo[at] and todo[at][2] <= cycle do
    local kind, _, a, b = table.unpack(todo[at])
    if kind == "keys" then keys[a] = b else ranks[a] = b end
    at = at + 1
  end
  if cycle > last + HZ and not over then
    over = true
    shown:close()
    manager.machine:exit()
  end
  return cycle
end

local space = manager.machine.devices[":maincpu"].spaces["program"]
taps = {                -- global: they end when they are collected
  space:install_read_tap(0x2c00, 0x2c07, "keys", function(offset, data)
    now()
    return (keys[row] >> (offset & 7)) & 1 == 1 and data & 0x7f or data
  end),
  space:install_read_tap(0x3000, 0x3000, "board", function()
    now()
    local seen = 255
    for rank = 0, 7 do
      if (mux >> rank) & 1 == 0 then seen = seen & ~ranks[rank] end
    end
    return seen & 255
  end),
  space:install_write_tap(0x2800, 0x2800, "mux", function(_, data) mux = data end),
  space:install_write_tap(0x3407, 0x3407, "row", function(_, data) row = data >> 7 end),
  space:install_write_tap(0x2000, 0x2000, "display", function(_, data)
    local cycle = now()
    if over then return end
    shift = shift >> 8 | data << 24
    bytes = cycle - written > 1000 and 1 or bytes + 1
    written = cycle
    local text = shift >> 31 == 1 and ~shift & 0xffffffff or shift
    if bytes == 4 and text ~= logged then
      logged = text
      shown:write(string.format("show %d %08x\n", cycle, text))
    end
  end),
}
