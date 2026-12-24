-- Uses of maps, GPS devices and prospecting picks, by the id that items name in `use_action`.

require("lua/lib/methods")
local fill = require("lua/lib/text").fill
local menus = require("lua/iuse/menus")

local flag_use_ups = JsonFlagId.new("USE_UPS")
local item_ups = ItypeId.new("UPS")

local lowest_level = -10
local highest_level = 10

local uses = {}

---@return TripointAbsOmt
function Character:overmap_pos() return gapi.bub_to_abs(self:get_pos_ms()):to_omt() end

---Lets the player pick one kind of place, highlights all of that kind on the overmap and shows one.
---@param user Character
---@param places TripointAbsOmt[]
local show_places = function(user, places)
  local groups, names = {}, {}
  for _, place in ipairs(places) do
    local name = gapi.overmap_terrain_name(place)
    if not groups[name] then
      groups[name] = {}
      table.insert(names, name)
    end
    table.insert(groups[name], place)
  end
  table.sort(names)
  local labels = {}
  for index, name in ipairs(names) do
    labels[index] = ("%s (%d)"):format(name, #groups[name])
  end
  local kind = menus.pick("", labels)
  if not kind then return end

  ---@type TripointAbsOmt[]
  local group = groups[names[kind]]
  gapi.highlight_on_overmap(group)
  local shown = assert(group[1])
  if #group > 1 then
    local menu = UiList.new()
    menu:add_choice({ text = locale.gettext("Closest"), hotkey = "c" })
    menu:add_choice({ text = locale.gettext("Random"), hotkey = "r" })
    local choice = menu:query()
    if choice < 0 then return end
    if choice == 1 then
      shown = assert(group[gapi.rng(1, #group)])
    else
      local here = user:overmap_pos()
      for _, place in ipairs(group) do
        if here:trig_dist(place) < here:trig_dist(shown) then shown = place end
      end
    end
  end
  gapi.show_overmap(shown)
end

---@param places TripointAbsOmt[]
local reveal = function(places)
  for _, place in ipairs(places) do
    overmapbuffer.reveal(place, 0)
  end
end

---@class ProspectPickOptions
---@field radius integer

uses.prospect_pick = {
  ---@return ProspectPickOptions
  read = function(options) return { radius = options.radius or 3 } end,
  can_use = function(params)
    local user = params.user
    if user:is_npc() then
      return false, locale.gettext("Actually how. You're an NPC. You can't do long actions. No.")
    end
    if user:is_mounted() then return false, locale.gettext("You can't prospect from a vehicle!") end
    if user:is_underwater() then return false, locale.gettext("You can't prospect underwater!") end
    return true
  end,
  -- TODO: This should take some time.
  use = function(params)
    local user = params.user
    ---@type ProspectPickOptions
    local options = params.options
    local search = OmtFindParams.new()
    search:set_search_range(0, options.radius)
    search:set_search_layers(lowest_level, highest_level)
    search:add_type("empty_rock", OtMatchType.TYPE)
    search.seen = false
    local here = user:overmap_pos()
    overmapbuffer.generate_around(here, options.radius)
    search:show_while_searching(locale.gettext("Please wait…"))
    reveal(overmapbuffer.find_all(here, search))
    local text = locale.gettext("You use the %s to gather a few samples and gauge where minerals may lie nearby.")
    user:tell({ kind = MsgType.info, text = fill(text, params.item:full_name()) })
    return 0
  end,
}

-- Land and water that the player has to survey in another way.
local natural_terrain = {
  "air",
  "forest",
  "forest_thick",
  "forest_water",
  "field",
  "lake_surface",
  "lake_shore",
  "swamp",
  "stream",
  "stream_corner",
  "stream_end",
  "river_center",
  "river_shore",
  "river_bank",
  "deep_water",
  "shallow_water",
}

---@class GpsOptions
---@field radius integer
---@field additional_charges_per_tile number

uses.gps_device = {
  ---@return GpsOptions
  read = function(options)
    return {
      radius = options.radius or 40,
      additional_charges_per_tile = options.additional_charges_per_tile or 0.1,
    }
  end,
  info = function(params)
    local text = locale.gettext("This item uses up (%.2f) additional charges per tile revealed.")
    return fill(text, params.options.additional_charges_per_tile)
  end,
  use = function(params)
    local user, item = params.user, params.item
    ---@type GpsOptions
    local options = params.options
    local input = PopupInputStr.new()
    input:title(locale.gettext("Search for location:"))
    input:width(40)
    local query = input:query_str()
    if #query < 3 then
      user:tell({ kind = MsgType.info, text = locale.gettext("Please enter at least 3 characters.") })
      return 0
    end

    local uses_ups = item:has_flag(flag_use_ups)
    local charges = uses_ups and user:charges_of(item_ups) or item:ammo_remaining()
    local search = OmtFindParams.new()
    search:set_search_range(0, options.radius)
    search:set_search_layers(0, highest_level)
    search:add_type(query, OtMatchType.CONTAINS)
    for _, terrain in ipairs(natural_terrain) do
      search:add_exclude_type(terrain, OtMatchType.TYPE)
    end
    search.explored = false
    search.max_results = math.floor(1 + charges / options.additional_charges_per_tile)
    search:show_while_searching(locale.gettext("Searching…"))
    local places = overmapbuffer.find_all(user:overmap_pos(), search)
    if #places == 0 then
      user:tell({ kind = MsgType.info, text = fill(locale.gettext('No locations found for "%s".'), query) })
      return 1
    end

    local price = 1 + #places * options.additional_charges_per_tile
    local can_pay = 1 + charges >= price
    if uses_ups then can_pay = user:has_charges(item_ups, math.floor(price)) end
    if not can_pay then
      local text = locale.gettext("Requires %.1f charges, but only %d remaining.")
      user:tell({ kind = MsgType.info, text = fill(text, price, charges - 1) })
      return 1
    end

    user:tell({ kind = MsgType.good, text = locale.gettext("You add the GPS results to your map.") })
    reveal(places)
    gapi.highlight_on_overmap({})
    show_places(user, places)
    return math.floor(price)
  end,
}

---@class OvermapMatch
---@field terrain string
---@field match OtMatchType

---@param list (string | { om_terrain: string?, om_terrain_match_type: string? })[]
---@return OvermapMatch[]
local read_matches = function(list)
  local matches = {}
  for _, entry in ipairs(list) do
    if type(entry) == "string" then
      table.insert(matches, { terrain = entry, match = OtMatchType.CONTAINS })
    else
      local name = entry.om_terrain_match_type or "CONTAINS"
      table.insert(matches, {
        terrain = assert(entry.om_terrain, "an entry has no om_terrain"),
        match = assert(OtMatchType[name], ("%s is no om_terrain_match_type"):format(name)),
      })
    end
  end
  return matches
end

---@class RevealMapOptions
---@field radius integer
---@field message string
---@field terrain OvermapMatch[] What a map reveals when someone reads it for the first time
---@field terrain_view OvermapMatch[] What it lists
---@field terrain_view_exclude OvermapMatch[] What it does not list

---Lists what the map can show that nobody has explored yet.
---@param params ItemUseParams
---@param center TripointAbsOmt
local show_revealed = function(params, center)
  local user = params.user
  ---@type RevealMapOptions
  local options = params.options
  gapi.highlight_on_overmap({})
  local search = OmtFindParams.new()
  search:set_search_range(0, options.radius)
  search:set_search_layers(lowest_level, highest_level)
  for _, entry in ipairs(options.terrain_view) do
    search:add_type(entry.terrain, entry.match)
  end
  for _, entry in ipairs(options.terrain_view_exclude) do
    search:add_exclude_type(entry.terrain, entry.match)
  end
  search.existing_only = true
  search.explored = false
  search:show_while_searching(locale.gettext("Please wait…"))
  local places = overmapbuffer.find_all(center, search)
  if #places == 0 then
    user:tell({ text = fill(locale.gettext("There isn't anything new on the %s."), params.item:full_name()) })
    return
  end
  show_places(user, places)
end

uses.reveal_map = {
  ---@return RevealMapOptions
  read = function(options)
    local terrain = options.terrain or {}
    return {
      radius = assert(options.radius, "radius is missing"),
      message = assert(options.message, "message is missing"),
      terrain = read_matches(terrain),
      terrain_view = read_matches(options.terrain_view or terrain),
      terrain_view_exclude = read_matches(
        options.terrain_view_exclude or { "subway", "hiway", "road", "forest_trail", "bridge", "roof" }
      ),
    }
  end,
  use = function(params)
    local user, item = params.user, params.item
    ---@type RevealMapOptions
    local options = params.options
    local is_known = item:is_used_by(user)
    if not is_known and gapi.get_avatar():get_pos_ms().z < 0 then
      user:tell({ text = fill(locale.gettext("You should read your %s when you get to the surface."), item:full_name()) })
      return 0
    elseif not user:can_see_fine_details() then
      user:tell({ text = locale.gettext("It's too dark to read.") })
      return 0
    end

    -- The place where the map lay first.
    local center = TripointAbsOmt.new(item:get_var_tri("reveal_map_center_omt", user:overmap_pos():raw()))
    if not is_known then
      local search = OmtFindParams.new()
      search:set_search_range(0, options.radius)
      search:set_search_layers(lowest_level, highest_level)
      for _, entry in ipairs(options.terrain) do
        search:add_type(entry.terrain, entry.match)
      end
      overmapbuffer.generate_around(center, options.radius)
      search:show_while_searching(locale.gettext("Please wait…"))
      reveal(overmapbuffer.find_all(center, search))
      if options.message ~= "" then
        user:tell({ kind = MsgType.good, text = locale.gettext(options.message) })
      end
      item:mark_used_by(user)
    end
    show_revealed(params, center)
    return 0
  end,
}

return uses
