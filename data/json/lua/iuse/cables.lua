-- Uses of cables that join vehicles, power grids and people, by the id that items name in `use_action`.

require("lua/lib/methods")
local helpers = require("lua/iuse/helpers")
local fill = helpers.fill

local flag_cable_spool = JsonFlagId.new("CABLE_SPOOL")
local flag_is_ups = JsonFlagId.new("IS_UPS")
local flag_solarpack_on = JsonFlagId.new("SOLARPACK_ON")
local item_ups = ItypeId.new("UPS")

-- What an end of a cable is on. Saves and the game store these numbers in the variables of the cable.
local link = { none = 0, self = 1, grid = 2, solar_pack = 3, ups = 4, vehicle = 5 }

local uses = {}

---@class CableEnd
---@field index 1 | 2
---@field link integer
---@field pos TripointAbsMs? The tile that it is on, if it is on a vehicle or a grid.

---@param opts { index: 1 | 2 }
---@return CableEnd
function Item:read_cable_end(opts)
  local index = opts.index
  local place = "source_p" .. index
  local pos = self:has_var(place) and TripointAbsMs.new(self:get_var_tri(place, Tripoint.new(0, 0, 0))) or nil
  return { index = index, link = math.floor(self:get_var_num("p" .. index, link.none)), pos = pos }
end

---@param cable_end CableEnd
function Item:store_cable_end(cable_end)
  self:set_var_num("p" .. cable_end.index, cable_end.link)
  if cable_end.pos then self:set_var_tri("source_p" .. cable_end.index, cable_end.pos:raw()) end
end

---@param opts { index: 1 | 2 }
function Item:clear_cable_end(opts)
  self:erase_var("p" .. opts.index)
  self:erase_var("source_p" .. opts.index)
end

---The end that is still loose and the other one. Nil if both are attached.
---@return CableEnd? loose
---@return CableEnd other
function Item:get_cable_ends()
  local first, second = self:read_cable_end({ index = 1 }), self:read_cable_end({ index = 2 })
  if first.link == link.none then return first, second end
  if second.link == link.none then return second, first end
  return nil, first
end

---@param pos TripointAbsMs
---@return WrappedVehicle?
local vehicle_at = function(pos) return gapi.get_map():get_vehicle_at(gapi.abs_to_bub(pos)) end

---Asks for a tile next to the avatar that has what the end shall be attached to.
---@param target integer
---@return TripointAbsMs?
function Character:choose_cable_place(target)
  local near = gapi.choose_adjacent(locale.gettext("Attach cable where?"))
  if not near then return nil end
  local pos = gapi.bub_to_abs(near)
  if target == link.vehicle and not vehicle_at(pos) then
    self:tell({ text = locale.gettext("There's no vehicle there.") })
    return nil
  end
  if target == link.grid and not gapi.get_map():has_grid_connector_at(pos) then
    self:tell({ text = locale.gettext("There's no grid connector there.") })
    return nil
  end
  return pos
end

---@param params ItemUseParams
---@param cable_end CableEnd
local attach = function(params, cable_end)
  local user, cable = params.user, params.item
  cable:store_cable_end(cable_end)
  cable:activate()
  cable:process_now(user)
  user:mod_moves(-15)
end

---@param cable Item
---@return integer
function Character:lose_cable(cable)
  self:tell({ kind = MsgType.bad, text = locale.gettext("You notice the cable has come loose!") })
  cable:reset_cable(self)
  return 0
end

---Asks what to attach an end to. `choices` holds the entries of the menu.
---@param title string
---@param choices { link: integer, text: string, enable: boolean? }[]
---@return integer? link
local ask_link = function(title, choices)
  local menu = UiList.new()
  menu:text(title)
  for i, choice in ipairs(choices) do
    menu:add(choice.link, choice.text)
    if choice.enable == false then assert(menu.entries[i]).enable = false end
  end
  local chosen = menu:query()
  return chosen >= 0 and chosen or nil
end

---@return { link: integer, text: string }
local respool = function() return { link = link.none, text = locale.gettext("Detach and re-spool the cable") } end

---@param params ItemUseParams
uses.TOW_ATTACH = function(params)
  local user, cable = params.user, params.item
  if not cable:has_flag(flag_cable_spool) then return 0 end
  local loose, other = cable:get_cable_ends()
  if loose then
    local choices = { { link = link.vehicle, text = locale.gettext("Attach loose end to vehicle") } }
    if other.link ~= link.none then table.insert(choices, 1, respool()) end
    local title = loose.index == 1 and locale.gettext("Using cable tow cable. Attached vehicle will tow the other:")
      or locale.gettext("Using cable tow cable. Attached vehicle will be towed:")
    local chosen = ask_link(title, choices)
    if chosen == link.none then
      cable:reset_cable(user)
      return 0
    elseif chosen ~= link.vehicle then
      gapi.add_msg(locale.gettext("Never mind"))
      return 0
    end
    loose.link, loose.pos = link.vehicle, user:choose_cable_place(link.vehicle)
    if not loose.pos then return 0 end
    attach(params, loose)
  end

  local puller, pulled = cable:read_cable_end({ index = 1 }), cable:read_cable_end({ index = 2 })
  if not puller.pos or not pulled.pos then return 0 end
  local first, second = vehicle_at(puller.pos), vehicle_at(pulled.pos)
  if not first or not second then return user:lose_cable(cable) end
  if first:is_same(second) then
    user:tell({ kind = MsgType.warning, text = locale.gettext("You cannot set a vehicle to tow itself!") })
    if loose then
      cable:clear_cable_end({ index = loose.index })
    else
      cable:reset_cable(user)
    end
    return 0
  end
  gapi.get_map():link_vehicles({ cable = cable, from = puller.pos, to = pulled.pos, tow = true })
  user:tell({
    kind = MsgType.good,
    text = fill(locale.gettext("You link up the %1$s and the %2$s."), first:name(), second:name()),
  })
  -- The cable is now part of the vehicles.
  return 1
end

---@param other CableEnd What the other end is attached to.
---@return integer? link
function Character:ask_power_link(other)
  local plugs_into_user = other.link == link.self
  local from_worn = plugs_into_user or other.link == link.none
  local to_map = other.link ~= link.ups and other.link ~= link.solar_pack
  local choices = {
    {
      link = link.self,
      text = locale.gettext("Attach cable to self"),
      enable = self:get_cable_bionic() ~= nil and not plugs_into_user,
    },
    { link = link.vehicle, text = locale.gettext("Attach cable to vehicle"), enable = to_map },
    { link = link.grid, text = locale.gettext("Attach cable to grid connector"), enable = to_map },
    {
      link = link.ups,
      text = locale.gettext("Attach cable to ups"),
      enable = from_worn and self:has_charges(item_ups, 1),
    },
    {
      link = link.solar_pack,
      text = locale.gettext("Attach cable to solar pack"),
      enable = from_worn and #self:get_items_if({ worn = true, flags = flag_solarpack_on }) > 0,
    },
  }
  if other.link ~= link.none then table.insert(choices, 1, respool()) end
  return ask_link(locale.gettext("Using cable:"), choices)
end

---Attaches the loose end to what the player chooses. Returns whether it is attached.
---@param ends { params: ItemUseParams, loose: CableEnd, other: CableEnd }
---@return boolean
local plug_in = function(ends)
  local params = ends.params
  local user, cable = params.user, params.item
  local loose, other = ends.loose, ends.other
  local chosen = user:ask_power_link(other)
  if chosen == link.none then cable:reset_cable(user) end
  if not chosen or chosen == link.none then return false end
  loose.link = chosen

  if chosen == link.self then
    user:tell({ kind = MsgType.info, text = locale.gettext("You attach the cable to the Cable Charger System.") })
  elseif chosen == link.solar_pack then
    user:tell({ kind = MsgType.info, text = locale.gettext("You attach the cable to the solar pack.") })
  elseif chosen == link.ups then
    local ups = user:is_avatar()
        and gapi.choose_item({
          title = locale.gettext("Choose UPS:"),
          ---@param item Item
          filter = function(item) return item:has_flag(flag_is_ups) end,
        })
      or nil
    if not ups then
      gapi.add_msg(locale.gettext("Never mind"))
      return false
    end
    ups:set_var_str("cable", "plugged_in")
    ups:activate()
    user:tell({ kind = MsgType.info, text = locale.gettext("You attach the cable to the UPS.") })
  else
    loose.pos = user:choose_cable_place(chosen)
    if not loose.pos then return false end
    if chosen == link.grid and other.link == link.grid then
      local text = loose.pos == other.pos
          and locale.gettext("That would be unwise to short-circuit this grid connector.")
        or locale.gettext("To directly connect two networks together, use a voltmeter instead.")
      user:tell({ kind = MsgType.info, text = text })
      return false
    end
  end
  attach(params, loose)
  return true
end

---@param params ItemUseParams
---@param source CableEnd What the cable plugs the user into.
---@return integer
local power_user = function(params, source)
  local user, cable = params.user, params.item
  local text
  if source.link == link.grid then
    text = locale.gettext("You are now plugged to the grid.")
  elseif source.link == link.solar_pack then
    text = locale.gettext("You are now plugged to the solar backpack.")
  elseif source.link == link.ups then
    text = locale.gettext("You are now plugged to the UPS.")
  elseif source.pos and vehicle_at(source.pos) then
    text = locale.gettext("You are now plugged to the vehicle.")
  else
    return user:lose_cable(cable)
  end
  user:tell({ kind = MsgType.good, text = text })
  user:find_cable_power()
  return 0
end

---@param places { params: ItemUseParams, from: TripointAbsMs, to: TripointAbsMs }
---@return integer
local power_vehicles = function(places)
  local params = places.params
  local user, cable = params.user, params.item
  local first, second = vehicle_at(places.from), vehicle_at(places.to)
  if not first or not second then return user:lose_cable(cable) end
  if first:is_same(second) then
    local text = locale.gettext("The %s already has access to its own electric system!")
    user:tell({ kind = MsgType.warning, text = string.format(text, first:name()) })
    cable:clear_cable_end({ index = 2 })
    return 0
  end
  gapi.get_map():link_vehicles({ cable = cable, from = places.from, to = places.to })
  local text = locale.gettext("You link up the electric systems of the %1$s and the %2$s.")
  user:tell({ kind = MsgType.good, text = fill(text, first:name(), second:name()) })
  return 1
end

---@param places { params: ItemUseParams, vehicle: TripointAbsMs, connector: TripointAbsMs }
---@return integer
local power_from_grid = function(places)
  local params = places.params
  local user, cable = params.user, params.item
  local vehicle = vehicle_at(places.vehicle)
  if not vehicle then return user:lose_cable(cable) end
  if not gapi.get_map():has_grid_connector_at(places.connector) then
    user:tell({ text = locale.gettext("There's no grid connection there.") })
    cable:reset_cable(user)
    return 0
  end
  gapi.get_map():link_vehicle_to_grid({ cable = cable, vehicle = places.vehicle, connector = places.connector })
  local text = locale.gettext("You connect the %s to the electric grid.")
  user:tell({ kind = MsgType.good, text = string.format(text, vehicle:name()) })
  return 1
end

---@param params ItemUseParams
uses.CABLE_ATTACH = function(params)
  local user, cable = params.user, params.item
  if not cable:has_flag(flag_cable_spool) then return 0 end
  local loose, other = cable:get_cable_ends()
  if not loose then
    if ask_link(locale.gettext("Using cable:"), { respool() }) then
      cable:reset_cable(user)
    else
      user:tell({ kind = MsgType.info, text = locale.gettext("Never mind.") })
    end
    return 0
  end
  if not plug_in({ params = params, loose = loose, other = other }) or other.link == link.none then return 0 end

  if loose.link == link.self then return power_user(params, other) end
  if other.link == link.self then return power_user(params, loose) end
  if not loose.pos or not other.pos then return 0 end
  if loose.link == link.vehicle and other.link == link.vehicle then
    local first, second = loose, other
    if loose.index == 2 then
      first, second = other, loose
    end
    return power_vehicles({ params = params, from = assert(first.pos), to = assert(second.pos) })
  end
  local on_vehicle, on_grid = loose, other
  if loose.link == link.grid then
    on_vehicle, on_grid = other, loose
  end
  return power_from_grid({ params = params, vehicle = assert(on_vehicle.pos), connector = assert(on_grid.pos) })
end

return uses
