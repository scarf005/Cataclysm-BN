-- Photos and the collection of monsters, which cameras, readers and memory cards save in item variables.

require("lua/lib/methods")
local helpers = require("lua/iuse/helpers")
local menus = require("lua/iuse/menus")
local scene = require("lua/iuse/photo_scene")

local morale_photos = MoraleTypeDataId.new("morale_photos")
local trait_psychopath = MutationBranchId.new("PSYCHOPATH")
local viewing_cooldown = TimeDuration.from_minutes(10)
local best_quality = 5

---Variable that old versions saved photos in. New photos go behind these.
local legacy_photos = "CAMERA_NPC_PHOTOS"

local photos = {}

---@class Photo
---@field quality integer From 0 to 5.
---@field name string
---@field description string

---@param quality integer
---@return string
photos.quality_name = function(quality)
  local names = {
    --~ photo quality adjective
    locale.gettext("awful"),
    locale.gettext("bad"),
    locale.gettext("not bad"),
    locale.gettext("good"),
    locale.gettext("fine"),
    locale.gettext("exceptional"),
  }
  return names[math.max(0, math.min(best_quality, quality)) + 1] or ""
end

---Reads the photos in a variable. Returns nil and reports an error if the text is broken, so that nobody overwrites it.
---@param name string
---@return Photo[]?
function Item:read_photos(name)
  local text = self:get_var_str(name, "")
  if text == "" then return {} end
  local list = gapi.parse_json(text)
  local is_valid = type(list) == "table"
  if is_valid then
    for _, photo in pairs(list) do
      is_valid = is_valid
        and type(photo) == "table"
        and math.tointeger(photo.quality) ~= nil
        and type(photo.name) == "string"
        and type(photo.description) == "string"
    end
  end
  if is_valid then return list end
  gdebug.debugmsg("Error reading photos: " .. name .. " of " .. self:tname(1, false, 0) .. " is not a list of photos")
  return nil
end

---@param opts { name: string, list: Photo[] }
function Item:write_photos(opts) self:set_var_str(opts.name, gapi.to_json(opts.list)) end

---@param first Photo[]
---@param second Photo[]
---@return Photo[]
photos.join = function(first, second)
  local all = {}
  for _, list in ipairs({ first, second }) do
    for _, photo in ipairs(list) do
      table.insert(all, photo)
    end
  end
  return all
end

---Reads the photos in a variable after those of old versions, and saves both together.
---@param name string
---@return Photo[]?
function Item:read_all_photos(name)
  local list = self:read_photos(name)
  if not list or self:get_var_str(legacy_photos, "") == "" then return list end
  local old = self:read_photos(legacy_photos)
  if not old then return list end
  local all = photos.join(old, list)
  self:write_photos({ name = name, list = all })
  self:erase_var(legacy_photos)
  return all
end

---Puts another text in the place of the first `find`.
---@param opts { text: string, find: string, by: string }
---@return string
photos.replace = function(opts)
  local text = opts.text
  local first, last = text:find(opts.find, 1, true)
  if not first or not last or opts.find == "" then return text end
  return text:sub(1, first - 1) .. opts.by .. text:sub(last + 1)
end

---Looking at photos lifts the mood, but only once in a while.
function Character:enjoy_photos()
  if self:has_trait(trait_psychopath) then return end
  local now = gapi.current_turn()
  local ready_at = math.tointeger(tonumber(self:get_value("digital_photos_ready"))) or 0
  if ready_at > now:to_turn() then return end
  self:add_morale(
    morale_photos,
    gapi.rng(15, 30),
    100,
    TimeDuration.from_hours(1),
    TimeDuration.from_minutes(30),
    false,
    nil
  )
  self:set_value("digital_photos_ready", tostring((now + viewing_cooldown):to_turn()))
end

---Lets the player browse photos.
---@param list Photo[]
function Character:browse_photos(list)
  if self:is_blind() then
    self:tell({ text = locale.gettext("You can't see the camera screen, you're blind.") })
    return
  end
  local labels = {}
  for index, photo in ipairs(list) do
    local name = photos.replace({ text = photo.name, find = self.name, by = locale.gettext("You") })
    labels[index] = name .. " [" .. photos.quality_name(photo.quality) .. "]"
  end
  while true do
    local photo = list[menus.pick(locale.gettext("Saved photos:"), labels) or 0]
    if not photo then return end
    gapi.show_text({ text = photo.description })
    self:enjoy_photos()
  end
end

---Lets the player browse the monsters that a device has photos or genome samples of.
---@param device Item
function Character:browse_monster_photos(device)
  local list = digital_media.get_monster_photos(device)
  local labels = {}
  for index, photo in ipairs(list) do
    local quality = photo.quality < 0 and locale.gettext("genome sample") or photos.quality_name(photo.quality)
    labels[index] = string.format("%s [%s]", photo.type:obj():nname(1), quality)
  end
  while true do
    local photo = list[menus.pick(locale.gettext("Your collection of monsters:"), labels) or 0]
    if not photo then return end
    gapi.popup(photo.type:obj():get_description())
    self:enjoy_photos()
  end
end

---Notes the quality of the photo of a monster type in a collection, a text such as `,mon_zombie,3,mon_dog,5,`.
---Keeps the better one. Returns the collection and the quality that it had before, or nil.
---@param opts { collection: string, type: string, quality: integer }
---@return string, integer?
photos.note_monster = function(opts)
  local collection = opts.collection
  if collection == "" then collection = "," end
  local _, last = collection:find("," .. opts.type .. ",", 1, true)
  if not last then return string.format("%s%s,%d,", collection, opts.type, opts.quality), nil end
  local digits = collection:match("^%-?%d+", last + 1) or ""
  local old = math.tointeger(tonumber(digits)) or 0
  if opts.quality > old then
    collection = collection:sub(1, last) .. tostring(opts.quality) .. collection:sub(last + 1 + #digits)
  end
  return collection, old
end

---Adds the monsters on a photo to the collection of a camera.
---@param opts { album: Item, monsters: Monster[], quality: integer }
function Character:save_monster_photos(opts)
  local collection = opts.album:get_var_str("CAMERA_MONSTER_PHOTOS", "")
  for _, monster in ipairs(opts.monsters) do
    local type = monster:get_type()
    local name = scene.highlight(monster:name(1))
    gapi.learn_creature_type(self, type)
    local old
    collection, old = photos.note_monster({ collection = collection, type = type:str(), quality = opts.quality })
    if old and not self:is_blind() then
      if opts.quality > old then
        local text = locale.gettext("The quality of %s image is better than the previous one.")
        self:tell({ text = string.format(text, name), kind = MsgType.good })
      elseif old == best_quality then
        local text = locale.gettext("The quality of stored %s image is already maximally detailed.")
        self:tell({ text = string.format(text, name) })
      else
        local text = locale.gettext("But the quality of %s image is worse than the previous one.")
        self:tell({ text = string.format(text, name), kind = MsgType.bad })
      end
    end
  end
  opts.album:set_var_str("CAMERA_MONSTER_PHOTOS", collection)
end

return photos
