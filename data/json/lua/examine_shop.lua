-- Examine actions of vending machines and elevators.

local common = require("lua/examine_common")
local fill, furn_name = common.fill, common.furn_name

local item_card = ItypeId.new("cash_card")

local moves_to_buy = 5

local flag_elevator = "ELEVATOR"
local highest_level, lowest_level = 10, -10
-- How far from its shaft on another level an elevator still arrives.
local max_misalign = 3

local examine = {}

---@class Ware
---@field id string
---@field item Item

---One entry for each name. Entries of the same type are numbered.
---@param pos TripointBubMs
---@return Ware[]
local list_wares = function(pos)
  local wares, named = {}, {}
  for _, item in ipairs(gapi.get_map():get_items_at(pos):items()) do
    local name = item:tname(1, true, 0)
    if not named[name] then
      named[name] = true
      table.insert(wares, { id = "", item = item })
    end
  end
  return wares
end

---@param wares Ware[]
local number_wares = function(wares)
  local seen = {}
  for _, ware in ipairs(wares) do
    local type = ware.item:get_type():str()
    local alike = seen[type] or 0
    seen[type] = alike + 1
    ware.id = "item:" .. type .. (alike == 0 and "" or "#" .. alike)
  end
end

---@param params ExamineParams
examine.vending = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local wares = list_wares(pos)
  if #wares == 0 then return gapi.add_msg(MsgType.info, locale.gettext("The vending machine is empty.")) end
  local money = user:charges_of(item_card)
  if money == 0 then gapi.popup(locale.gettext("You need some money on a cash card to buy things.")) end

  ---@return ItemListView
  local read = function()
    number_wares(wares)
    local rows = {}
    for _, ware in ipairs(wares) do
      local price = math.floor(ware.item:price(false))
      table.insert(rows, {
        id = ware.id,
        item = ware.item,
        mark = "1",
        note = gapi.format_money(price),
        columns = {
          { key = "count", label = locale.gettext("Count"), value = "1" },
          {
            key = "price",
            label = locale.gettext("Price"),
            value = gapi.format_money(price),
            color = price > money and "c_red" or nil,
          },
        },
      })
    end
    return {
      title = furn_name(map, pos),
      stats = { { key = "money", label = locale.gettext("Money left:"), value = gapi.format_money(money) } },
      rows = rows,
    }
  end

  local used = false
  ---@param id string
  ---@return boolean
  local buy = function(id)
    for index, ware in ipairs(wares) do
      if ware.id == id then
        local price = math.floor(ware.item:price(false))
        if price > money then
          gapi.popup(locale.gettext("You can't afford that item."))
          return false
        end
        if not used then user:mod_moves(-moves_to_buy) end
        used = true
        money = money - price
        user:use_charges(item_card, price)
        table.remove(wares, index)
        user:i_add_or_drop(map:detach_item_at(pos, ware.item))
        break
      end
    end
    if #wares == 0 then gapi.add_msg(locale.gettext("With a beep, the empty vending machine shuts down.")) end
    return #wares == 0
  end

  gapi.show_item_list({ kind = "vending", keys = "VENDING_MACHINE", read = read, pick = buy })
end

---@param vehicle { name: string, inside: boolean }
---@param place string
local warn_blocked = function(vehicle, place)
  gapi.popup(fill(locale.gettext("%1$s %2$s is blocking the elevator."), vehicle.name, place))
end

---The first vehicle that is only partly on the tiles.
---@param vehicles { name: string, inside: boolean }[]
---@return { name: string, inside: boolean }?
local find_partly_inside = function(vehicles)
  for _, vehicle in ipairs(vehicles) do
    if not vehicle.inside then return vehicle end
  end
end

---Asks for a level that has an elevator near the same place. Nil if the player wants none.
---@param pos TripointBubMs
---@return integer?
local choose_level = function(pos)
  local square = gapi.bub_to_abs(pos):to_omt()
  local menu = UiList.new()
  menu:title(locale.gettext("Please select destination floor"))
  local levels = {}
  for level = highest_level, lowest_level, -1 do
    local there = assert(gapi.tiles_on_level({ pos }, { around = pos, level = level })[1])
    if gapi.nearest_tile_with_flag({ pos = there, flag = flag_elevator, radius = max_misalign }) then
      local name = gapi.overmap_terrain_name(TripointAbsOmt.new(square.x, square.y, level))
      local here = level == pos.z and locale.gettext(" (this floor)") or ""
      common.add_choice(menu, { text = string.format("%3iF %s%s", level, name, here), enable = level ~= pos.z })
      table.insert(levels, level)
    end
  end
  return levels[menu:query() + 1]
end

---@param params ExamineParams
examine.elevator = function(params)
  local user, pos = params.user, params.pos
  local terrain = overmapbuffer.ter(gapi.bub_to_abs(pos):to_omt())
  local answer = gapi.run_hook("on_elevator_try_use", {
    player = user,
    pos = pos,
    om_terrain = terrain:str_id():str(),
  })
  if answer.allowed == false then return end

  local cabin = gapi.connected_tiles(user:get_pos_ms(), flag_elevator)
  local blocking = find_partly_inside(gapi.vehicles_over(cabin))
  if blocking then return warn_blocked(blocking, locale.gettext("here")) end

  local level = choose_level(pos)
  if not level then return end
  local there = gapi.vehicles_over(gapi.tiles_on_level(cabin, { around = pos, level = level }))
  blocking = find_partly_inside(there) or there[1]
  if blocking then return warn_blocked(blocking, locale.gettext("at the destination floor")) end

  gapi.move_to_level(cabin, { around = pos, level = level, flag = flag_elevator })
  -- The shaft can be a few tiles off on that level.
  local spot = gapi.nearest_tile_with_flag({ pos = user:get_pos_ms(), flag = flag_elevator, radius = max_misalign })
  if spot then gapi.place_player_local_at(spot) end
  gapi.record_avatar_move()
end

return examine
