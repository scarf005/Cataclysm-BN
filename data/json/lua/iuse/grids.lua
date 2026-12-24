-- Uses of tools that show and change the connections of electric and fluid grids between overmap tiles.

local helpers = require("lua/iuse/helpers")
local charges_to_use, fill, tell = helpers.charges_to_use, helpers.fill, helpers.tell

local lowest_level, highest_level = -10, 10

---@class GridKind
---@field requirement string What a connection takes for each tile that it joins.
---@field connections fun(pos: TripointAbsOmt): TripointRelOmt[]
---@field tiles fun(pos: TripointAbsOmt): TripointAbsOmt[]
---@field join fun(from: TripointAbsOmt, to: TripointAbsOmt): boolean
---@field part fun(from: TripointAbsOmt, to: TripointAbsOmt): boolean
---@field add_text fun(): string
---@field remove_text fun(): string

---@type GridKind
local electric = {
  requirement = "add_grid_connection",
  connections = overmapbuffer.electric_grid_connectivity_at,
  tiles = overmapbuffer.electric_grid_at,
  join = overmapbuffer.add_grid_connection,
  part = overmapbuffer.remove_grid_connection,
  add_text = function() return locale.gettext("Add connection in direction: %s") end,
  remove_text = function() return locale.gettext("Remove connection in direction: %s") end,
}

---@type GridKind
local fluid = {
  requirement = "add_fluid_grid_connection",
  connections = overmapbuffer.fluid_grid_connectivity_at,
  tiles = overmapbuffer.fluid_grid_at,
  join = overmapbuffer.add_fluid_grid_connection,
  part = overmapbuffer.remove_fluid_grid_connection,
  add_text = function() return locale.gettext("Add fluid grid connection in direction: %s") end,
  remove_text = function() return locale.gettext("Remove fluid grid connection in direction: %s") end,
}

---@generic T
---@param list T[]
---@param value T
---@return boolean
local contains = function(list, value)
  for _, entry in ipairs(list) do
    if entry == value then return true end
  end
  return false
end

---@param counts { from: integer, to: integer, same: boolean }
---@return string
local describe = function(counts)
  local larger = math.max(counts.from, counts.to)
  if counts.same then
    return string.format(
      locale.gettext("You are connecting two locations in the same grid, with %d elements."),
      larger
    )
  elseif counts.from == 1 or counts.to == 1 then
    return string.format(locale.gettext("You are extending a grid with %d elements."), larger)
  end
  return string.format(
    locale.gettext("You are connecting a grid with %d elements to a grid with %d elements."),
    counts.from,
    counts.to
  )
end

---Makes the player pay for a connection. Returns whether they did.
---@param user Character
---@param opts { requirement: string, size: integer, summary: string }
---@return boolean
local pay = function(user, opts)
  local needed = assert(requirements.get(opts.requirement)) * opts.size
  if not user:has_requirement(needed) then
    gapi.popup(string.format("%s\n%s\n%s", opts.summary, needed:list_missing(), needed:list_all()))
    return false
  end
  local question
  if opts.size == 0 then
    question = string.format(
      locale.gettext("%s\nThis action will not consume any resources.\nAre you sure?"),
      opts.summary
    )
  else
    question = string.format("%s\n%s\n%s", opts.summary, needed:list_all(), locale.gettext("Are you sure?"))
  end
  if not gapi.query_yn(question) then return false end
  user:use_requirement(needed)
  return true
end

---Makes a use that adds or removes a connection of a grid to a neighboring overmap tile.
---@param kind GridKind
---@return fun(params: ItemUseParams): integer
local modify_connections = function(kind)
  return function(params)
    local here = gapi.bub_to_abs(params.pos):to_omt()
    local connections = kind.connections(here)
    local directions = gapi.six_cardinal_directions()
    local menu = UiList.new()
    for i, direction in ipairs(directions) do
      local text = contains(connections, direction) and kind.remove_text() or kind.add_text()
      menu:add(i, string.format(text, gapi.direction_name(gapi.direction_from(direction))))
      local level = params.pos.z + direction.z
      assert(menu.entries[i]).enable = level >= lowest_level and level <= highest_level
    end
    local direction = directions[menu:query()]
    if not direction then return 0 end

    local there = here + direction
    if contains(connections, direction) then
      kind.part(here, there)
      return 0
    end
    local from, to = kind.tiles(here), kind.tiles(there)
    local same = contains(from, there)
    local paid = pay(params.user, {
      requirement = kind.requirement,
      size = same and 0 or #from + #to,
      summary = describe({ from = #from, to = #to, same = same }),
    })
    if paid and kind.join(here, there) then return charges_to_use(params.item) end
    return 0
  end
end

local uses = {
  MODIFY_GRID_CONNECTIONS = modify_connections(electric),
  MODIFY_FLUID_GRID_CONNECTIONS = modify_connections(fluid),
}

---@param params ItemUseParams
uses.REPORT_FLUID_GRID_CONNECTIONS = function(params)
  local user = params.user
  local here = gapi.bub_to_abs(params.pos):to_omt()
  local names = {}
  for _, direction in ipairs(fluid.connections(here)) do
    table.insert(names, gapi.direction_name(gapi.direction_from(direction)))
  end
  tell(user, {
    text = #names == 0 and locale.gettext("This fluid grid has no connections.")
      or string.format(locale.gettext("This fluid grid has connections: %s."), table.concat(names, ", ")),
  })

  local storage = overmapbuffer.fluid_grid_storage_at(here)
  tell(user, {
    text = fill(
      locale.gettext("Fluid stored: %1$s/%2$s %3$s."),
      gapi.format_volume(storage.stored),
      gapi.format_volume(storage.capacity),
      gapi.volume_units_abbr()
    ),
  })
  local liquids = {}
  for _, liquid in ipairs(storage.liquids) do
    if liquid.volume:to_milliliter() > 0 then
      local name = liquid.type:obj():get_name(1)
      table.insert(liquids, fill(locale.gettext("%1$s: %2$s"), name, gapi.format_volume(liquid.volume)))
    end
  end
  tell(user, {
    text = #liquids == 0 and locale.gettext("Fluids: empty.")
      or string.format(locale.gettext("Fluids: %s."), table.concat(liquids, ", ")),
  })
  return 0
end

return uses
