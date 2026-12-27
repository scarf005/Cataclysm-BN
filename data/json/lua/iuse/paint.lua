-- Spray cans, configurable painters and paint chippers.
local fill = require("lua/iuse/helpers").fill
local options = require("lua/iuse/read_options")
local no_paint = JsonFlagId.new("NO_PAINT")
local clear = assert(rgb_colors.try_parse("#00000000"))
local both, foreground, background = 0, 1, 2
local vehicle, roof, furniture, items, terrain, graffiti = 1, 2, 3, 4, 5, 6
local uses = {}

local function cancel()
  gapi.add_msg(locale.gettext("Never mind."))
  return 0
end

---@param tool Item
---@return RGBColor
local function paint_color(tool)
  if not tool:has_var("PAINT_COLOR") then
    local color = rgb_colors.get_random("")
    tool:set_var_col("PAINT_COLOR", color)
    tool:set_var_col("tint_color", color)
  end
  return tool:get_var_col("PAINT_COLOR")
end

-- The old enum was written as an integer. Its JSON reader also accepted quoted names.
---@param tool Item
---@return integer
local function paint_layer(tool)
  if not tool:has_var("PAINT_LAYER") then tool:set_var_str("PAINT_LAYER", "0") end
  local stored = tool:get_var_str("PAINT_LAYER", "")
  if stored == "1" or stored == '"fg"' then return foreground end
  if stored == "2" or stored == '"bg"' then return background end
  return both
end

---@param tool Item
local function change_layer(tool)
  local previous = paint_layer(tool)
  local menu = UiList.new()
  menu:title(locale.gettext("Paint Which Layer"))
  local labels = { locale.gettext("Both"), locale.gettext("Foreground"), locale.gettext("Background") }
  for index, label in ipairs(labels) do
    menu:add(index - 1, label .. (previous == index - 1 and "*" or ""))
  end
  local choice = menu:query()
  if choice >= 0 then tool:set_var_str("PAINT_LAYER", tostring(choice)) end
end

---@param tool Item
local function change_color(tool)
  local menu = UiList.new()
  menu:title(locale.gettext("Choose Color"))
  menu:half_height()
  local names = {}
  for _, name in pairs(rgb_colors.get_all_named_colors()) do
    table.insert(names, name)
    menu:add(#names - 1, name)
  end
  local name = names[menu:query() + 1]
  if not name then return end
  local color = rgb_colors.try_parse(name) or clear
  tool:set_var_col("PAINT_COLOR", color)
  tool:set_var_col("tint_color", color)
  tool:erase_var("tint_color_fg")
  tool:erase_var("tint_color_bg")
end

---@param params ItemUseParams
local function configure(params)
  if params.options.color_swap then
    local menu = UiList.new()
    menu:title(locale.gettext("Configure Painter"))
    menu:add(1, locale.gettext("Change Layer"))
    menu:add(2, locale.gettext("Change Color"))
    local choice = menu:query()
    if choice < 0 then return cancel() end
    if choice == 2 then
      change_color(params.item)
      return 0
    end
  end
  change_layer(params.item)
  return 0
end

---@type IuseFunctionTable
uses.paint_stuff_cfg = {
  read = function(given) return options.with_defaults(given, { color_swap = false }) end,
  on_placed = function(params) paint_layer(params.item) end,
  use = configure,
  on_tick = configure,
}

---@param it Item
local function paintable(it)
  local kind = it:get_type():obj()
  return kind.phase == Phase.solid and not kind:has_flag(no_paint) and not it:is_corpse() and not it:is_food()
end

---@param map Map
---@param pos TripointBubMs
local function can_paint_furniture(map, pos)
  return map:is_inbounds(pos) and not map:get_furn_at(pos):str_id():is_null() and not map:has_furn_flag_at("NO_PAINT", pos)
end

---@param map Map
---@param pos TripointBubMs
local function can_paint_terrain(map, pos)
  return map:is_inbounds(pos)
    and not map:has_ter_flag_at("NO_FLOOR", pos)
    and not map:has_ter_flag_at("LIQUID", pos)
    and not map:has_ter_flag_at("SWIMMABLE", pos)
    and not map:has_ter_flag_at("NO_PAINT", pos)
end

---@param map Map
---@param pos TripointBubMs
---@return integer
local function choose_mode(map, pos)
  local has_items, has_vehicle, has_furn, has_ter = false, false, false, false
  for _, p in ipairs(map:points_in_radius(pos, 1)) do
    has_items = has_items or map:has_items_at(p)
    has_vehicle = has_vehicle or map:get_vehicle_at(p) ~= nil
    has_furn = has_furn or can_paint_furniture(map, p)
    has_ter = has_ter or can_paint_terrain(map, p)
  end
  local menu = UiList.new()
  menu:title(locale.gettext("Paint What?"))
  local count, last = 0, 0
  ---@param mode integer
  ---@param label string
  local function add(mode, label)
    count, last = count + 1, mode
    menu:add(mode, label)
  end
  if has_items then add(items, locale.gettext("Item")) end
  if has_vehicle then
    add(vehicle, locale.gettext("Vehicle"))
    add(roof, locale.gettext("Vehicle Roof"))
  end
  if has_furn then add(furniture, locale.gettext("Furniture")) end
  if has_ter then
    add(terrain, locale.gettext("Terrain"))
    add(graffiti, locale.gettext("Graffiti"))
  end
  return count > 1 and menu:query() or last
end

---@param map Map
---@return Item[]?
local function choose_items(map)
  ---@param pos TripointBubMs
  local function allowed(pos)
    for _, it in ipairs(map:get_items_at(pos):items()) do
      if paintable(it) then return true end
    end
    return false
  end
  local pos = gapi.choose_adjacent_highlight(locale.gettext("Paint which Items?"), locale.gettext("There is nothing to paint nearby."), allowed)
  if not pos then return end
  local targets, seen, types = {}, {}, {}
  for _, it in ipairs(map:get_items_at(pos):items()) do
    if paintable(it) then
      table.insert(targets, it)
      local id = it:get_type()
      if not seen[id:str()] then
        seen[id:str()] = true
        table.insert(types, id)
      end
    end
  end
  if #types == 0 then return end
  if #types == 1 then return targets end
  local menu = UiList.new()
  menu:title(locale.gettext("Paint Items"))
  menu:add(0, locale.gettext("Everything"))
  for i, id in ipairs(types) do menu:add(i, id:obj():get_name(1)) end
  local choice = menu:query()
  if choice < 0 then return end
  if choice == 0 then return targets end
  local selected = {}
  for _, it in ipairs(targets) do
    if it:get_type() == types[choice] then table.insert(selected, it) end
  end
  return selected
end

---@param map Map
local function choose_vehicle(map)
  local seen = {} ---@type WrappedVehicle[]
  ---@param pos TripointBubMs
  local function allowed(pos)
    local veh = map:get_vehicle_at(pos)
    if not veh then return false end
    for _, other in ipairs(seen) do
      if veh:is_same(other) then return false end
    end
    table.insert(seen, veh)
    return true
  end
  ---@param pos TripointBubMs
  local function name(pos) return assert(map:get_vehicle_at(pos)):name() end
  return gapi.choose_adjacent_uilist(locale.gettext("Paint which vehicle?"), locale.gettext("There is nothing to paint nearby."), allowed, name)
end

---@class PaintTarget
---@field name string
---@field cost number
---@field vars? table<string, string>
---@field write? fun(key: string, value: string?)
---@field part? { fg: RGBColor, bg: RGBColor }
---@field set_part? fun(fg: RGBColor, bg: RGBColor)

---@param it Item
---@return PaintTarget
local function item_target(it)
  return {
    name = it:type_name(1), cost = it:count(), vars = it:vars_table(),
    write = function(key, value)
      if value then it:set_var_str(key, value) else it:erase_var(key) end
    end,
  }
end

---@class PaintArea
---@field map Map
---@field mode integer
---@field vehicle? WrappedVehicle

---@param area PaintArea
---@param pos TripointBubMs
---@return PaintTarget?
local function tile_target(area, pos)
  local map = area.map
  if area.vehicle then
    local veh = map:get_vehicle_at(pos)
    if not veh or not veh:is_same(area.vehicle) then return end
    local top = area.mode == roof
    local part = map:visible_part({ pos = pos, roof = top })
    if not part or not paintable(part.base) then return end
    return {
      name = fill(locale.gettext("%s's %s"), veh:name(), part.name),
      cost = 1, part = part,
      set_part = function(fg, bg) map:set_part_color({ pos = pos, roof = top, fg = fg, bg = bg }) end,
    }
  end
  local furn = area.mode == furniture
  local allowed = furn and can_paint_furniture or can_paint_terrain
  if not allowed(map, pos) then return end
  local cost = map:has_flag_at("TINY", pos) and 0.25 or map:has_flag_at("SHORT", pos) and 0.5 or 1
  return {
    name = furn and map:get_furn_at(pos):obj():name() or map:get_ter_at(pos):obj():name(),
    cost = cost,
    vars = furn and map:get_furn_vars_table_at(pos) or map:get_ter_vars_table_at(pos),
    write = function(key, value)
      if furn then
        if value then map:set_furn_var_at(pos, key, value) else map:erase_furn_var_at(pos, key) end
      elseif value then
        map:set_ter_var_at(pos, key, value)
      else
        map:erase_ter_var_at(pos, key)
      end
    end,
  }
end

---@param target PaintTarget
local function colors(target)
  if target.part then return target.part.bg, target.part.fg end
  local vars = assert(target.vars)
  local base = vars.tint_color and rgb_colors.try_parse(vars.tint_color) or clear
  local fg = vars.tint_color_fg and rgb_colors.try_parse(vars.tint_color_fg) or base
  local bg = vars.tint_color_bg and rgb_colors.try_parse(vars.tint_color_bg) or base
  return bg, fg
end

---@param target PaintTarget
---@param paint { color: RGBColor, layer: integer }
local function tint(target, paint)
  -- RGBColorPair stores background first. Keep the original single-layer comparison
  -- and the color copied to the other layer on a vehicle part.
  local first, second = colors(target)
  local color, layer = paint.color, paint.layer
  if (layer == background or first == color) and (layer == foreground or second == color) then return false end
  if target.set_part then
    target.set_part(layer == background and first or color, layer == foreground and second or color)
  else
    local write = assert(target.write)
    if layer == both then
      write("tint_color", color:hex())
      write("tint_color_fg", nil)
      write("tint_color_bg", nil)
    else
      write(layer == foreground and "tint_color_fg" or "tint_color_bg", color:hex())
    end
  end
  return true
end

-- Fractional costs accumulate in single precision before rounding up once per use.
---@param n number
local function float(n) return (string.unpack("f", string.pack("f", n))) end

---@param params ItemUseParams
local function paint(params)
  local map, user, tool = gapi.get_map(), params.user, params.item
  local mode = choose_mode(map, params.pos)
  if mode <= 0 then return cancel() end
  if mode == graffiti then
    local pos = gapi.choose_adjacent(locale.gettext("Spray where?"))
    if not pos or not user:write_graffiti({ pos = pos, prompt = locale.gettext("Spray What?") }) then return cancel() end
    return math.ceil(params.options.charge_cost)
  end

  local area = { map = map, mode = mode } ---@type PaintArea
  local targets, first, last
  if mode == items then
    targets = choose_items(map)
    if not targets then return cancel() end
  else
    local start = params.pos
    local title = mode == furniture and locale.gettext("Paint Furniture") or locale.gettext("Paint Terrain")
    if mode == vehicle or mode == roof then
      local pos = choose_vehicle(map)
      if not pos then return cancel() end
      area.vehicle = map:get_vehicle_at(pos)
      if not area.vehicle then return cancel() end
      start, title = pos, locale.gettext("Paint Vehicle")
    end
    first, last = gapi.choose_area(title, start, false)
    if not first or not last then return cancel() end
  end

  local coat = { color = paint_color(tool), layer = paint_layer(tool) }
  local cost = params.options.charge_cost / (coat.layer == both and 1 or 2)
  local used = 0
  ---@param target PaintTarget
  local function apply(target)
    local needed = float(used + float(target.cost * cost))
    if needed > tool:ammo_remaining() then
      local left = tool:ammo_remaining() - math.ceil(used)
      local text = locale.vgettext("Your %s has %d charge but needs %d.", "Your %s has %d charges but needs %d.", left)
      user:tell({ kind = MsgType.info, text = fill(text, tool:full_name(), left, math.ceil(needed)) })
      return false
    end
    if tint(target, coat) then
      local text = coat.color == clear and fill(locale.gettext("You strip the paint from the %s."), target.name)
        or fill(locale.gettext("You paint the %s %s."), target.name, coat.color:name())
      user:tell({ kind = MsgType.info, text = text })
      used = needed
      user:mod_moves(-TimeDuration.from_seconds(30):to_turns())
    end
    return true
  end
  if targets then
    for _, it in ipairs(targets) do
      if not apply(item_target(it)) then break end
    end
  elseif first and last then
    for y = first.y, last.y do
      for x = first.x, last.x do
        local target = tile_target(area, TripointBubMs.new(x, y, first.z))
        if target and not apply(target) then return math.max(0, math.ceil(used)) end
      end
    end
  end
  return math.max(0, math.ceil(used))
end

---@type IuseFunctionTable
uses.paint_stuff = {
  read = function(given)
    local opts = options.with_defaults(given, { charge_cost = 1 })
    opts.charge_cost = float(opts.charge_cost)
    return opts
  end,
  on_placed = function(params) paint_color(params.item) end,
  can_use = function(params)
    if params.item:ammo_remaining() < params.options.charge_cost then
      return false, fill(locale.gettext("The %s doesn't have enough charges."), params.item:full_name())
    end
    return true
  end,
  info = function(params)
    local tool = params.item
    local name = "Unknown"
    if tool:has_var("PAINT_COLOR") then
      local color = tool:get_var_col("PAINT_COLOR")
      if color == clear then return { { category = "TOOL", text = locale.gettext("<bold>Paint Solvent</bold>") } } end
      name = color:name()
    end
    return { { category = "TOOL", text = fill(locale.gettext("<bold>Paint Color</bold>: %s"), name) } }
  end,
  use = paint,
  on_tick = paint,
}

return uses
