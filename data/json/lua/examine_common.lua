-- What the examine actions share.

local flag_forage_poison = JsonFlagId.new("FORAGE_POISON")
local flag_forage_hallu = JsonFlagId.new("FORAGE_HALLU")
local flag_hidden_poison = JsonFlagId.new("HIDDEN_POISON")
local flag_hidden_hallu = JsonFlagId.new("HIDDEN_HALLU")
local trait_proboscis = MutationBranchId.new("PROBOSCIS")
local trait_beak = MutationBranchId.new("BEAK_HUM")
local body_mouth = BodyPartTypeId.new("mouth")

local season_winter = 3

require("lua/lib/methods")
local one_in = require("lua/lib/random").one_in
local fill = require("lua/lib/text").fill

---@param pos TripointBubMs
---@return string
function Map:furn_id_at(pos) return self:get_furn_at(pos):str_id():str() end

---@param pos TripointBubMs
---@return string
function Map:ter_id_at(pos) return self:get_ter_at(pos):str_id():str() end

---@param pos TripointBubMs
---@param id string
local set_furn = function(pos, id) gapi.get_map():set_furn_at(pos, FurnId.new(id):int_id()) end

---@param pos TripointBubMs
---@param id string
local set_ter = function(pos, id) gapi.get_map():set_ter_at(pos, TerId.new(id):int_id()) end

---@param pos TripointBubMs
---@return string
function Map:ter_name_at(pos) return self:get_ter_at(pos):obj():name() end

---Says what is there, as a tile without an examine action does.
---@param params ExamineParams
local look = function(params)
  local map = gapi.get_map()
  local name = map:furn_id_at(params.pos) ~= "f_null" and map:get_furn_at(params.pos):obj():name()
    or map:ter_name_at(params.pos)
  gapi.add_msg(string.format(locale.gettext("That is a %s."), name))
end

---The first tile next to `pos`, or `pos` itself, that has this flag. Nil if there is none.
---@param pos TripointBubMs
---@param flag string
---@return TripointBubMs?
local find_flag_near = function(pos, flag)
  local map = gapi.get_map()
  for _, tile in ipairs(map:points_in_radius(pos, 1)) do
    if map:has_flag_at(flag, tile) then return tile end
  end
end

---Adds an entry to a menu. The menu returns the place of the chosen entry, counted from 0.
---@param opts { text: string, enable: boolean?, hotkey: string? }
function UiList:add_choice(opts)
  local index = #self.entries
  self:add(index, opts.text)
  local entry = assert(self.entries[index + 1])
  if opts.enable ~= nil then entry.enable = opts.enable end
  if opts.hotkey then entry:set_hotkey(opts.hotkey) end
end

---@param pos TripointBubMs
---@return string
function Map:furn_name_at(pos) return self:get_furn_at(pos):obj():name() end

---@class MenuEntry
---@field id integer What the menu returns for the entry.
---@field text string
---@field key string?
---@field desc string?
---@field enabled boolean? Defaults to true.

---@param entry MenuEntry
function UiList:add_entry(entry)
  self:add_w_desc(entry.id, entry.text, entry.desc or "")
  local added = self.entries[#self.entries]
  if entry.enabled == false then added.enable = false end
  if entry.key then added:set_hotkey(entry.key) end
end

---Asks for a number up to `max`, which the field starts with.
---@param title string
---@param max integer
---@return integer
local ask_amount = function(title, max)
  local input = PopupInputStr.new()
  input:title(title)
  input:width(20)
  input:text(tostring(max))
  return input:query_int()
end

---Takes a harvested item, or drops it if it does not fit or `drop` is set.
---@param opts { id: string, drop: boolean? }
function Character:take_harvest(opts)
  local item = gapi.create_item(ItypeId.new(opts.id), -1)
  if item:has_flag(flag_forage_poison) and one_in(10) then
    item:set_flag(flag_hidden_poison)
    item.poison = gapi.rng(2, 7)
  end
  if item:has_flag(flag_forage_hallu) and not item:has_flag(flag_hidden_poison) and one_in(10) then
    item:set_flag(flag_hidden_hallu)
  end
  if
    not opts.drop
    and self:can_pick_volume(item:volume())
    and self:can_pick_weight(item:weight(), not gapi.get_option_bool("DANGEROUS_PICKUPS"))
  then
    self:tell({ text = string.format(locale.gettext("You harvest: %s."), item:tname(1, true, 0)) })
    self:add_item(item)
  else
    self:tell({ text = string.format(locale.gettext("You harvest and drop: %s."), item:tname(1, true, 0)) })
    gapi.get_map():add_item(self:get_pos_ms(), item)
  end
end

---Whether the user can drink nectar and is hungry enough for it.
---@param nectar Item
---@return boolean
function Character:can_drink_nectar(nectar)
  return (self:has_active_mutation(trait_proboscis) or self:has_active_mutation(trait_beak))
    and self:max_stored_kcal() - self:get_stored_kcal() > nectar:get_kcal()
    and not self:wearing_something_on(body_mouth:int_id())
end

return {
  season_winter = season_winter,
  one_in = one_in,
  set_furn = set_furn,
  set_ter = set_ter,
  find_flag_near = find_flag_near,
  look = look,
  fill = fill,
  ask_amount = ask_amount,
}
