-- Uses that leave a trap, a vehicle or a field on the map, by the id that items name in `use_action`.

local helpers = require("lua/iuse/helpers")
local fill = helpers.fill

local quality_dig = QualityId.new("DIG")
local skill_traps = SkillId.new("traps")

local digging_level = 3
-- What it costs to walk over open ground.
local open_ground = 2

local uses = {}

---@class PlacedTrap
---@field trap TrapId
---@field done_message string
---@field practice integer
---@field moves integer

---@class PlaceTrapOptions: PlacedTrap
---@field allow_underwater boolean
---@field allow_under_player boolean
---@field needs_solid_neighbor boolean The trap hangs between two obstacles, like a tripwire
---@field needs_neighbor_terrain TerId?
---@field bury_question string Empty for a trap that cannot be buried
---@field bury PlacedTrap The trap if it is buried
---@field outer_layer_trap TrapId What lies around the middle of a trap that is larger than a tile

---@param options { trap: string?, done_message: string?, practice: integer?, moves: integer? }
---@return PlacedTrap
local read_trap = function(options)
  return {
    trap = options.trap and TrapId.new(options.trap) or TrapId.NULL_ID(),
    done_message = options.done_message or "",
    practice = options.practice or 0,
    moves = options.moves or 100,
  }
end

-- What is wrong with the `bury` object of a use, by the options that `read` made of it.
---@type table<PlaceTrapOptions, string>
local bury_problems = setmetatable({}, { __mode = "k" })

---@type table<string, true?>
local bury_options = { trap = true, done_message = true, practice = true, moves = true }

---Finds what `read` drops from `bury`, which the game does not look into.
---@param options { bury: table?, bury_question: string? }
---@return string?
local find_bury_problem = function(options)
  if not options.bury then return nil end
  if (options.bury_question or "") == "" then return "bury has no effect without bury_question" end
  local unknown = {}
  for name in pairs(options.bury) do
    if not bury_options[name] and name:sub(1, 2) ~= "//" then table.insert(unknown, ("'%s'"):format(name)) end
  end
  if #unknown == 0 then return nil end
  table.sort(unknown)
  return "bury has no option " .. table.concat(unknown, ", ")
end

---Whether the tiles on two opposite sides are obstacles.
---@param pos TripointBubMs
---@return boolean
local is_between_obstacles = function(pos)
  local map = gapi.get_map()
  for _, side in ipairs({ { 1, 0 }, { 0, 1 }, { 1, 1 }, { 1, -1 } }) do
    local offset = TripointRelMs.new(side[1], side[2], 0)
    if map:move_cost(pos + offset) ~= open_ground and map:move_cost(pos - offset) ~= open_ground then return true end
  end
  return false
end

---@param pos TripointBubMs
---@param terrain TerId
---@return boolean
local is_beside_terrain = function(pos, terrain)
  local map = gapi.get_map()
  for _, tile in ipairs(map:points_in_radius(pos, 1)) do
    if map:get_ter_at(tile):str_id() == terrain then return true end
  end
  return false
end

---Whether a trap can go on a tile. Tells the avatar why not. A hidden trap there goes off.
---@param opts { pos: TripointBubMs, name: string, options: PlaceTrapOptions }
---@return boolean
function Character:can_place_trap(opts)
  local pos, name, options = opts.pos, opts.name, opts.options
  local map = gapi.get_map()
  local problem
  if not options.allow_under_player and pos == self:get_pos_ms() then
    problem = fill(locale.gettext("Yeah.  Place the %s at your feet.  Real damn smart move."), name)
  elseif map:move_cost(pos) ~= open_ground then
    problem = fill(locale.gettext("You can't place a %s there."), name)
  elseif options.needs_solid_neighbor and not is_between_obstacles(pos) then
    problem = fill(locale.gettext("You must place the %s between two solid tiles."), name)
  elseif options.needs_neighbor_terrain and not is_beside_terrain(pos, options.needs_neighbor_terrain) then
    local terrain = options.needs_neighbor_terrain:obj():name()
    problem = fill(locale.gettext("The %s needs a %s adjacent to it."), name, terrain)
  end
  if not problem then
    local trap = map:get_trap_at(pos):obj()
    if trap:is_null() then return true end
    if not trap:can_see(pos, self) then
      self:tell({ kind = MsgType.bad, text = fill(locale.gettext("You trigger a %s!"), trap:name()) })
      map:trigger_trap_at(pos, self)
      return false
    end
    problem = fill(locale.gettext("You can't place a %s there.  It contains a trap already."), name)
  end
  self:tell({ kind = MsgType.info, text = problem })
  return false
end

---Sets a trap that the character knows about.
---@param pos TripointBubMs
---@param trap TrapId
function Character:lay_trap(pos, trap)
  local id = trap:int_id()
  gapi.get_map():set_trap_at(pos, id)
  if not id:obj():can_see(pos, self) then self:add_known_trap(pos, id) end
end

uses.place_trap = {
  ---@return PlaceTrapOptions
  read = function(options)
    local placed = read_trap(options) --[[@as PlaceTrapOptions]]
    placed.allow_underwater = options.allow_underwater or false
    placed.allow_under_player = options.allow_under_player or false
    placed.needs_solid_neighbor = options.needs_solid_neighbor or false
    placed.needs_neighbor_terrain = options.needs_neighbor_terrain and TerId.new(options.needs_neighbor_terrain)
    placed.bury_question = options.bury_question or ""
    -- Without the question nobody can bury the trap, so `bury` is reported and not read.
    placed.bury = read_trap(placed.bury_question ~= "" and options.bury or {})
    placed.outer_layer_trap = options.outer_layer_trap and TrapId.new(options.outer_layer_trap) or TrapId.NULL_ID()
    bury_problems[placed] = find_bury_problem(options)
    return placed
  end,
  check = function(params) return bury_problems[params.options] end,
  use = function(params)
    local user, name = params.user, params.item:full_name()
    ---@type PlaceTrapOptions
    local options = params.options
    if not options.allow_underwater and user:is_kept_by_diving() then return 0 end
    if user:is_mounted() then
      user:tell({ kind = MsgType.info, text = locale.gettext("You can't do that while mounted.") })
      return 0
    end
    local pos = gapi.choose_adjacent(fill(locale.gettext("Place %s where?"), name))
    if not pos or not user:can_place_trap({ pos = pos, name = name, options = options }) then return 0 end

    local map = gapi.get_map()
    local radius = options.trap:obj():get_radius()
    local outer_radius = options.outer_layer_trap:obj():get_radius()
    local distance = radius + outer_radius + 1
    if radius > 0 then
      local here = user:get_pos_ms()
      -- `choose_adjacent` gave the direction. The middle of the trap is further away.
      local offset = pos - here --[[@as TripointRelMs]]
      pos = (here + offset * distance) --[[@as TripointBubMs]]
      for _, tile in ipairs(map:points_in_radius(pos, outer_radius)) do
        if not user:can_place_trap({ pos = tile, name = name, options = options }) then
          local text =
            locale.gettext("That trap needs a space in %d tiles radius to be clear, centered %d tiles from you.")
          user:tell({ kind = MsgType.info, text = fill(text, outer_radius, distance) })
          return 0
        end
      end
    end

    ---@type PlacedTrap
    local placed = options
    if
      options.bury_question ~= ""
      and user:has_quality(quality_dig, digging_level)
      and map:get_ter_at(pos):obj():is_diggable()
      and gapi.query_yn(locale.gettext(options.bury_question))
    then
      placed = options.bury
    end

    if placed.done_message ~= "" then
      user:tell({ kind = MsgType.info, text = fill(locale.gettext(placed.done_message), distance) })
    end
    user:practice(skill_traps, placed.practice, 99, false)
    user:mod_moves(-placed.moves)
    user:lay_trap(pos, placed.trap)
    for _, tile in ipairs(map:points_in_radius(pos, placed.trap:obj():get_radius())) do
      if tile ~= pos then user:lay_trap(tile, options.outer_layer_trap) end
    end
    return 1
  end,
}

---@class UnfoldVehicleOptions
---@field vehicle_name string
---@field unfold_msg string
---@field moves integer
---@field tools_needed table<string, integer> The user needs one of each. The number has no meaning.
---@field full_battery boolean

uses.unfold_vehicle = {
  ---@return UnfoldVehicleOptions
  read = function(options)
    return {
      vehicle_name = options.vehicle_name or error("vehicle_name is missing"),
      unfold_msg = options.unfold_msg or "",
      moves = options.moves or 0,
      tools_needed = options.tools_needed or {},
      full_battery = options.full_battery or false,
    }
  end,
  use = function(params)
    local user, item, map = params.user, params.item, gapi.get_map()
    ---@type UnfoldVehicleOptions
    local options = params.options
    if user:is_kept_by_diving() or user:is_kept_by_riding() then return 0 end
    local tools = {}
    for tool in pairs(options.tools_needed) do
      table.insert(tools, tool)
    end
    table.sort(tools)
    for _, tool in ipairs(tools) do
      local id = ItypeId.new(tool)
      if not user:has_amount(id, 1) then
        user:tell({ text = fill(locale.gettext("You need %s to do it!"), id:obj():get_name(1)) })
        return 0
      end
    end

    local pos = user:get_pos_ms()
    local vehicle = map:place_vehicle({
      pos = pos,
      prototype = options.vehicle_name,
      fuel = options.full_battery and 100 or 0,
      folds_into = item:get_type(),
    })
    if not vehicle then
      local text = locale.gettext("There's no room to unfold the %s.")
      user:tell({ kind = MsgType.info, text = fill(text, item:full_name()) })
      return 0
    end
    vehicle:set_owner(user)
    if options.unfold_msg ~= "" then
      user:tell({ text = fill(locale.gettext(options.unfold_msg), item:full_name()) })
    end
    user:mod_moves(-options.moves)
    -- A vehicle that somebody folded before leaves its user standing beside the seat.
    if not item:has_var("folding_bicycle_parts") then map:board_vehicle_at(pos, user) end
    return 1
  end,
}

---@class EmitOptions
---@field emits string[] Each id once
---@field scale_qty boolean Emits more for each charge

uses.emit_actor = {
  ---@return EmitOptions
  read = function(options)
    local emits = options.emits or {}
    local sources, seen = {}, {}
    for _, source in ipairs(type(emits) == "table" and emits or { emits }) do
      if not seen[source] then table.insert(sources, source) end
      seen[source] = true
    end
    return {
      emits = sources,
      scale_qty = options.scale_qty or false,
    }
  end,
  check = function(params)
    ---@type EmitOptions
    local options = params.options
    if options.scale_qty and not params.type:is_stackable() then
      return "scale_qty has no effect, because the item is not counted by charges"
    end
  end,
  use = function(params)
    ---@type EmitOptions
    local options = params.options
    local item, map = params.item, gapi.get_map()
    local scale = options.scale_qty and item:is_stackable() and item.charges or 1
    for _, source in ipairs(options.emits) do
      map:emit_field({ pos = params.pos, source = FieldEmitId.new(source), scale = scale })
    end
    return 1
  end,
}

return uses
