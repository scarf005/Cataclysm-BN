-- What the examine actions share.

local flag_forage_poison = JsonFlagId.new("FORAGE_POISON")
local flag_forage_hallu = JsonFlagId.new("FORAGE_HALLU")
local flag_hidden_poison = JsonFlagId.new("HIDDEN_POISON")
local flag_hidden_hallu = JsonFlagId.new("HIDDEN_HALLU")

local season_winter = 3

local one_in = function(chance) return gapi.rng(0, chance - 1) == 0 end

---@param map Map
---@param pos TripointBubMs
---@return string
local furn_at = function(map, pos) return map:get_furn_at(pos):str_id():str() end

---@param map Map
---@param pos TripointBubMs
---@return string
local ter_at = function(map, pos) return map:get_ter_at(pos):str_id():str() end

---@param map Map
---@param pos TripointBubMs
---@param id string
local set_furn = function(map, pos, id) map:set_furn_at(pos, FurnId.new(id):int_id()) end

---@param map Map
---@param pos TripointBubMs
---@param id string
local set_ter = function(map, pos, id) map:set_ter_at(pos, TerId.new(id):int_id()) end

---@param map Map
---@param pos TripointBubMs
---@return string
local ter_name = function(map, pos) return map:get_ter_at(pos):obj():name() end

---Says what is there, as a tile without an examine action does.
---@param params ExamineParams
local look = function(params)
  local map = gapi.get_map()
  local name = furn_at(map, params.pos) ~= "f_null" and map:get_furn_at(params.pos):obj():name()
    or ter_name(map, params.pos)
  gapi.add_msg(string.format(locale.gettext("That is a %s."), name))
end

---Shows a message only if the user is the avatar.
---@param user Character
---@param text string
local tell = function(user, text)
  if user:is_avatar() then gapi.add_msg(text) end
end

---Fills the numbered places of a text, such as `%1$s` or `%2$.3f`, which a translation can reorder.
---@param text string
---@return string
local fill = function(text, ...)
  local values = { ... }
  return (
    text:gsub("%%(%d)%$([%d%.]*%a)", function(index, format)
      return string.format("%" .. format, values[math.tointeger(index)])
    end)
  )
end

---The first tile next to `pos`, or `pos` itself, that has this flag. Nil if there is none.
---@param map Map
---@param pos TripointBubMs
---@param flag string
---@return TripointBubMs?
local find_flag_near = function(map, pos, flag)
  for _, tile in ipairs(map:points_in_radius(pos, 1)) do
    if map:has_flag_at(flag, tile) then return tile end
  end
end

---@param map Map
---@param pos TripointBubMs
---@return string
local furn_name = function(map, pos) return map:get_furn_at(pos):obj():name() end

---Takes a harvested item, or drops it if it does not fit or `drop` is set.
---@param user Character
---@param id string
---@param drop boolean
local harvest = function(user, id, drop)
  local item = gapi.create_item(ItypeId.new(id), -1)
  if item:has_flag(flag_forage_poison) and one_in(10) then
    item:set_flag(flag_hidden_poison)
    item.poison = gapi.rng(2, 7)
  end
  if item:has_flag(flag_forage_hallu) and not item:has_flag(flag_hidden_poison) and one_in(10) then
    item:set_flag(flag_hidden_hallu)
  end
  if
    not drop
    and user:can_pick_volume(item:volume())
    and user:can_pick_weight(item:weight(), not gapi.get_option_bool("DANGEROUS_PICKUPS"))
  then
    tell(user, string.format(locale.gettext("You harvest: %s."), item:tname(1, true, 0)))
    user:add_item(item)
  else
    tell(user, string.format(locale.gettext("You harvest and drop: %s."), item:tname(1, true, 0)))
    gapi.get_map():add_item(user:get_pos_ms(), item)
  end
end

return {
  season_winter = season_winter,
  one_in = one_in,
  furn_at = furn_at,
  ter_at = ter_at,
  set_furn = set_furn,
  set_ter = set_ter,
  ter_name = ter_name,
  furn_name = furn_name,
  find_flag_near = find_flag_near,
  look = look,
  tell = tell,
  fill = fill,
  harvest = harvest,
}
