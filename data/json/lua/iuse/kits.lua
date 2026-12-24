-- Uses of items that are unpacked, opened or set up, and of the bathroom scale, by the id that items
-- name in `use_action`.

require("lua/lib/methods")
local fill = require("lua/iuse/helpers").fill

local flag_fit = JsonFlagId.new("FIT")
local furniture_null = FurnId.new("f_null")

local uses = {}

---@class WeighSelfOptions
---@field max_weight Mass The heaviest weight that the scale can show.

uses.weigh_self = {
  ---@param options table
  read = function(options)
    ---@type WeighSelfOptions
    return { max_weight = Mass.parse(options.max_weight or "0 g") }
  end,
  ---@param params ItemUseParams
  use = function(params)
    local user = params.user
    if user:is_mounted() then
      user:tell({ kind = MsgType.info, text = locale.gettext("You cannot weigh yourself while mounted.") })
      return 0
    end
    ---@type WeighSelfOptions
    local options = params.options
    local weight = gapi.convert_weight(user:get_weight())
    local max_weight = gapi.convert_weight(options.max_weight)
    if weight > max_weight then
      local text = locale.gettext("ERROR: Max weight of %.0f %s exceeded")
      gapi.popup(string.format(text, max_weight, gapi.weight_units()))
    else
      gapi.popup(string.format("%.0f %s", weight, gapi.weight_units()))
    end
    return 0
  end,
  info = function()
    return locale.gettext("Use this item to weigh yourself.  Includes everything you are wearing.")
  end,
}

---@class UnpackOptions
---@field group string? The item group of what is inside.
---@field items_fit boolean Whether all the armor fits.

uses.unpack = {
  ---@param options table
  read = function(options)
    ---@type UnpackOptions
    return { group = options.group, items_fit = options.items_fit or false }
  end,
  ---@param params ItemUseParams
  use = function(params)
    local user, package = params.user, params.item
    ---@type UnpackOptions
    local options = params.options
    local name = package:full_name()
    package:detach()
    user:tell({ text = fill(locale.gettext("You unpack the %s."), name) })
    if not options.group then return 0 end

    -- Armor of the same type as the armor before it fits as that one does, so that pairs match.
    local last_armor ---@type Item?
    for _, content in ipairs(gapi.get_map():create_item_group_at(user:get_pos_ms(), options.group)) do
      if content:is_armor() then
        if options.items_fit then
          content:set_flag(flag_fit)
        elseif last_armor and content:get_type() == last_armor:get_type() then
          if last_armor:has_flag(flag_fit) then
            content:set_flag(flag_fit)
          else
            content:unset_flag(flag_fit)
          end
        end
        last_armor = content
      end
    end
    return 0
  end,
  info = function() return locale.gettext("This item could be unpacked to receive something.") end,
}

---@class RevealContentsOptions
---@field group string? The item group of what is inside.
---@field open_message string Said for each thing inside, with the name of the opened item in `%s`.

uses.reveal_contents = {
  ---@param options table
  read = function(options)
    ---@type RevealContentsOptions
    return { group = options.group, open_message = options.open_message or "" }
  end,
  ---@param params ItemUseParams
  use = function(params)
    local user, package = params.user, params.item
    ---@type RevealContentsOptions
    local options = params.options
    local contents = options.group
        and gapi.get_map():create_item_group_at(user:get_pos_ms(), options.group)
      or {}
    if options.open_message ~= "" then
      for _, content in ipairs(contents) do
        user:tell({ text = fill(options.open_message, package:full_name()) .. content:full_name() .. "!" })
      end
    end
    package:detach()
    return 0
  end,
}

---@class PlaceNpcOptions
---@field npc_class_id string The template of the NPC.
---@field summon_msg string
---@field moves integer
---@field place_randomly boolean

uses.place_npc = {
  ---@param options table
  read = function(options)
    ---@type PlaceNpcOptions
    return {
      npc_class_id = (assert(options.npc_class_id, "needs `npc_class_id`")),
      summon_msg = options.summon_msg or "",
      moves = options.moves or 100,
      place_randomly = options.place_randomly or false,
    }
  end,
  ---@param params ItemUseParams
  use = function(params)
    local user = params.user
    ---@type PlaceNpcOptions
    local options = params.options
    local map = gapi.get_map()
    local pos ---@type TripointBubMs?
    if options.place_randomly then
      -- As in the game before, this picks among the tiles that nobody can stand on, and then
      -- refuses the one that it picked.
      local blocked = {}
      for _, tile in ipairs(map:points_in_radius(user:get_pos_ms(), 1)) do
        if not map:is_passable(tile) then table.insert(blocked, tile) end
      end
      if #blocked > 0 then pos = blocked[gapi.rng(1, #blocked)] end
    else
      pos = gapi.choose_adjacent(locale.gettext("Place npc where?"))
    end
    if not pos then return 0 end
    if not map:is_passable(pos) then
      user:tell({ kind = MsgType.info, text = locale.gettext("There is no square to spawn npc in!") })
      return 0
    end

    if gapi.get_option_bool("STATIC_NPC") then map:place_npc(pos, options.npc_class_id) end
    user:mod_moves(-options.moves)
    if options.summon_msg ~= "" then
      user:tell({ kind = MsgType.info, text = locale.gettext(options.summon_msg) })
    end
    return 1
  end,
}

---@class DeployTentOptions
---@field radius integer How far the walls are from the center.
---@field wall FurnId
---@field floor FurnId
---@field floor_center FurnId? The furniture of the center, if it differs from the floor.
---@field door_opened FurnId
---@field door_closed FurnId
---@field broken_type ItypeId? What a damaged tent gives when it is taken down.

uses.deploy_tent = {
  ---@param options table
  read = function(options)
    ---@type DeployTentOptions
    return {
      radius = options.radius or 1,
      wall = FurnId.new(options.wall or ""),
      floor = FurnId.new(options.floor or ""),
      floor_center = options.floor_center and FurnId.new(options.floor_center),
      door_opened = FurnId.new(options.door_opened or ""),
      door_closed = FurnId.new(options.door_closed or ""),
      broken_type = options.broken_type and ItypeId.new(options.broken_type),
    }
  end,
  ---@param params ItemUseParams
  use = function(params)
    local user, tent = params.user, params.item
    ---@type DeployTentOptions
    local options = params.options
    local radius = options.radius
    local diameter = 2 * radius + 1
    if user:is_mounted() then
      user:tell({ text = locale.gettext("You cannot do that while mounted.") })
      return 0
    end
    local query = locale.gettext("Put up the %s where (%dx%d clear area)?")
    local direction = gapi.choose_direction(fill(query, tent:full_name(), diameter, diameter))
    if not direction then return 0 end

    local map = gapi.get_map()
    ---@param text string
    local refuse = function(text)
      gapi.add_msg(MsgType.info, text)
      return 0
    end
    -- The center is `radius + 1` tiles away from the user.
    local away = radius + 1
    local center = user:get_pos_ms() + TripointRelMs.new(away * direction.x, away * direction.y, 0)
    -- First check that there is enough room.
    for _, tile in ipairs(map:points_in_radius(center, radius)) do
      local vehicle = map:get_vehicle_at(tile)
      if vehicle then return refuse(fill(locale.gettext("The %s is in the way."), vehicle:name())) end
      local creature = gapi.get_creature_at(tile)
      if creature then return refuse(fill(locale.gettext("%s is in the way."), creature:disp_name(false, true))) end
      local furniture = map:get_furn_at(tile)
      local has_furniture = furniture:str_id() ~= furniture_null
      if not map:is_passable(tile) or not map:has_flag_at("FLAT", tile) then
        local ground = has_furniture and furniture:obj():name() or map:get_ter_at(tile):obj():name()
        local text = locale.gettext("The %s in that direction isn't suitable for placing the %s.")
        return refuse(fill(text, ground, tent:full_name()))
      end
      if has_furniture then
        return refuse(fill(locale.gettext("There is already furniture (%s) there."), furniture:obj():name()))
      end
    end
    -- Make a square of floor surrounded by wall.
    for _, tile in ipairs(map:points_in_radius(center, radius)) do
      map:set_furn_at(tile, options.wall:int_id())
    end
    for _, tile in ipairs(map:points_in_radius(center, radius - 1)) do
      map:set_furn_at(tile, options.floor:int_id())
    end
    if options.floor_center then map:set_furn_at(center, options.floor_center:int_id()) end
    map:set_furn_at(user:get_pos_ms() + direction, options.door_closed:int_id())
    gapi.add_msg(MsgType.info, fill(locale.gettext("You set up the %s on the ground."), tent:full_name()))
    gapi.add_msg(MsgType.info, locale.gettext("Examine the center square to pack it up again."))
    return 1
  end,
}

return uses
