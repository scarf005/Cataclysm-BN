-- Taking photos and looking at them.

require("lua/lib/methods")
local fill = require("lua/examine_common").fill
local helpers = require("lua/iuse/helpers")
local menus = require("lua/iuse/menus")
local photos = require("lua/iuse/photos")
local scene = require("lua/iuse/photo_scene")
local storage = require("lua/iuse/digital_storage")
local one_in = helpers.one_in

local effect_blind = EffectTypeId.new("blind")
local flag_camera_pro = JsonFlagId.new("CAMERA_PRO")
local album_var = "CAMERA_EXTENDED_PHOTOS"

---Whether a photo of the tiles around `aim` shows this tile.
---@param aim TripointBubMs
---@param pos TripointBubMs
---@return boolean
local is_on_photo = function(aim, pos) return math.abs(pos.x - aim.x) <= 2 and math.abs(pos.y - aim.y) <= 2 end

---Whether someone in the line of sight ends up as the subject, or the photo goes past them.
---@param opts { pos: TripointBubMs, aim: TripointBubMs }
---@return "none" | "past" | "center" | "blocked"
function Character:find_photo_obstacle(opts)
  local monster = gapi.get_monster_at(opts.pos, true)
  local who = gapi.get_character_at(opts.pos, false)
  local is_center = opts.pos == opts.aim
  if monster then
    local size = monster:get_type():obj().size
    local is_small = size == MonsterSize.TINY or size == MonsterSize.SMALL
    if not is_center and (is_small or monster:is_unreal()) then return "past" end
    if not is_on_photo(opts.aim, opts.pos) then
      local text = locale.gettext("A %s got in the way of your photo.")
      self:tell({ text = string.format(text, monster:name(1)), kind = MsgType.warning })
      return "blocked"
    end
    if not is_center then return "past" end
    if monster:is_unreal() then
      self:tell({ text = locale.gettext("Strange… there's nothing in the center of picture?") })
    end
    return "center"
  end
  if who then
    if is_center and who:is_hallucination() then
      local text = locale.gettext("Strange… %s's not visible on the picture?")
      self:tell({ text = string.format(text, who.name) })
    elseif not is_on_photo(opts.aim, opts.pos) then
      local text = locale.gettext("%s got in the way of your photo.")
      self:tell({ text = string.format(text, who.name), kind = MsgType.warning })
      return "blocked"
    elseif not is_center then
      return "past"
    end
    return "center"
  end
  return is_center and "center" or "none"
end

---Finds the tile that the camera catches on the way to `target`.
---@param target TripointBubMs
---@return { pos: TripointBubMs, in_focus: boolean }
function Character:find_photo_subject(target)
  local here = self:bub_pos()
  local line = {}
  for _, pos in ipairs(gapi.line_to(here, target, 0)) do
    table.insert(line, pos)
  end
  table.insert(line, target)
  local aim, in_focus = target, true
  for index, pos in ipairs(line) do
    ---@type TripointBubMs?
    local next_pos = line[index + 1]
    if next_pos and not gapi.has_clear_view(here, next_pos) then
      self:tell({ text = locale.gettext("You have the wrong camera focus.") })
      in_focus = false
      aim = pos
    end
    local obstacle = self:find_photo_obstacle({ pos = pos, aim = aim })
    if obstacle == "blocked" then return { pos = pos, in_focus = false } end
    if obstacle == "center" then return { pos = pos, in_focus = in_focus } end
  end
  return { pos = aim, in_focus = in_focus }
end

---The quality of a photo, which falls with the distance.
---@param opts { camera: Item, distance: integer, in_focus: boolean }
---@return integer
function Character:roll_photo_quality(opts)
  local bonus = opts.camera:has_flag(flag_camera_pro) and gapi.rng(5, 10) or 0
  local quality = 20 - gapi.rng(opts.distance, opts.distance * 2) * 2 + bonus
  quality = math.max(0, math.min(5, quality))
  if self:is_blind() then quality = quality // 2 end
  return opts.in_focus and quality or math.max(0, quality - 1)
end

---The flash can blind those who are near.
---@param opts { photo: PhotoDescription, distance: integer }
function Character:use_flash(opts)
  if opts.distance >= 4 then return end
  local names = {}
  ---@param creature Creature
  ---@param name string
  local try_blind = function(creature, name)
    if not one_in(opts.distance + 2) then return end
    creature:add_effect(effect_blind, TimeDuration.from_turns(gapi.rng(5, 10)))
    table.insert(names, scene.highlight(name))
  end
  for _, monster in ipairs(opts.photo.monsters) do
    if monster:has_flag(MonsterFlag.SEES) then try_blind(monster, monster:name(1)) end
  end
  for _, who in ipairs(opts.photo.characters) do
    if not who:is_blind() then try_blind(who, who.name) end
  end
  if #names == 0 then return end
  self:tell({ text = string.format(locale.gettext("%s looks blinded."), scene.list(names)) })
end

---@param photo PhotoDescription
---@return boolean
function Character:is_on_photo(photo)
  for _, who in ipairs(photo.characters) do
    if who:bub_pos() == self:bub_pos() then return true end
  end
  return false
end

---@param camera Item
---@return integer
function Character:take_photo(camera)
  local target = gapi.look_around()
  if not target then
    self:tell({ text = locale.gettext("Never mind.") })
    return 0
  end
  self:mod_moves(-50)
  gapi.sound({
    pos = self:bub_pos(),
    volume = "50 dB",
    category = "activity",
    text = locale.gettext("Click."),
    id = "tool",
    variant = "camera_shutter",
  })

  local subject = self:find_photo_subject(target)
  local distance = assert(self:bub_pos():rl_dist(subject.pos))
  local quality = self:roll_photo_quality({ camera = camera, distance = distance, in_focus = subject.in_focus })
  local photo = scene.describe({ from = self:bub_pos(), aim = subject.pos })

  local album = digital_media.get_album(camera)
  local list = album:read_all_photos(album_var)
  if list then
    table.insert(list, { quality = quality, name = photo.name, description = photo.description })
    album:write_photos({ name = album_var, list = list })
  end

  if self:is_on_photo(photo) then
    if photo.name == scene.highlight(self.name) then
      self:tell({ text = locale.gettext("You took a selfie.") })
    else
      local name = photos.replace({ text = photo.name, find = self.name, by = locale.gettext("Yourself") })
      self:tell({ text = fill(locale.gettext("You took a selfie with %1$s."), name) })
    end
  else
    if self:is_blind() then
      self:tell({ text = string.format(locale.gettext("You took a photo of %s."), photo.name) })
    else
      local text = locale.gettext("You took a photo of %1$s. It is %2$s.")
      self:tell({ text = fill(text, photo.name, photos.quality_name(quality)) })
    end
    self:use_flash({ photo = photo, distance = distance })
  end
  if #photo.monsters > 0 then
    self:save_monster_photos({ album = album, monsters = photo.monsters, quality = quality })
  end
  if list then digital_media.update_album(camera, #list) end
  return camera:charges_per_use()
end

---Whether the user can read the screen. Says so if not.
---@return boolean
function Character:can_see_camera_screen()
  if not self:is_blind() then return true end
  self:tell({ text = locale.gettext("You can't see the camera screen, you're blind.") })
  return false
end

---@param params ItemUseParams
---@return integer
local use_camera = function(params)
  local user, camera = params.user, params.item
  digital_media.migrate(camera)
  local album = digital_media.find_album(camera)
  local has_photos = album ~= nil
    and (album:get_var_str(album_var, "") ~= "" or album:get_var_str("CAMERA_NPC_PHOTOS", "") ~= "")
  local has_monsters = album ~= nil and album:get_var_str("CAMERA_MONSTER_PHOTOS", "") ~= ""

  ---@type MenuAction[]
  local actions = {
    { text = locale.gettext("Take a photo"), hotkey = "t", run = function() return user:take_photo(camera) end },
  }
  if album and has_photos then
    table.insert(actions, {
      text = locale.gettext("List photos"),
      hotkey = "l",
      run = function()
        user:browse_photos(album:read_all_photos(album_var) or {})
        return camera:charges_per_use()
      end,
    })
  end
  if album and has_monsters then
    table.insert(actions, {
      text = locale.gettext("Your collection of monsters"),
      hotkey = "m",
      run = function()
        if not user:can_see_camera_screen() then return 0 end
        user:browse_monster_photos(album)
        return camera:charges_per_use()
      end,
    })
  end
  if has_photos or has_monsters then
    table.insert(actions, {
      text = locale.gettext("Upload photos to memory card"),
      hotkey = "u",
      run = function()
        if not user:can_see_camera_screen() then return 0 end
        return user:export_files({ device = camera, file = album }) and camera:charges_per_use() or 0
      end,
    })
  else
    table.insert(actions, { text = locale.gettext("No photos in memory"), hotkey = "l", enable = false })
  end
  table.insert(actions, {
    text = locale.gettext("Wipe this camera's storage"),
    hotkey = "w",
    run = function() return user:wipe_device(camera) and camera:charges_per_use() or 0 end,
  })
  return menus.run({ actions = actions, text = locale.gettext("What to do with camera?") })
end

return { uses = { CAMERA = use_camera } }
