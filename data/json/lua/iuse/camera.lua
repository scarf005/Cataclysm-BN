-- Taking photos and looking at them.

local fill = require("lua/examine_common").fill
local helpers = require("lua/iuse/helpers")
local menus = require("lua/iuse/menus")
local photos = require("lua/iuse/photos")
local scene = require("lua/iuse/photo_scene")
local storage = require("lua/iuse/digital_storage")
local charges_to_use, one_in, tell = helpers.charges_to_use, helpers.one_in, helpers.tell

local effect_blind = EffectTypeId.new("blind")
local flag_camera_pro = JsonFlagId.new("CAMERA_PRO")
local album_var = "CAMERA_EXTENDED_PHOTOS"

---Whether a photo of the tiles around `aim` shows this tile.
---@param aim TripointBubMs
---@param pos TripointBubMs
---@return boolean
local is_on_photo = function(aim, pos) return math.abs(pos.x - aim.x) <= 2 and math.abs(pos.y - aim.y) <= 2 end

---Whether someone in the line of sight ends up as the subject, or the photo goes past them.
---@param user Character
---@param opts { pos: TripointBubMs, aim: TripointBubMs }
---@return "none" | "past" | "center" | "blocked"
local find_obstacle = function(user, opts)
  local monster = gapi.get_monster_at(opts.pos, true)
  local who = gapi.get_character_at(opts.pos, false)
  local is_center = opts.pos == opts.aim
  if monster then
    local size = monster:get_type():obj().size
    local is_small = size == MonsterSize.TINY or size == MonsterSize.SMALL
    if not is_center and (is_small or scene.is_unreal(monster)) then return "past" end
    if not is_on_photo(opts.aim, opts.pos) then
      local text = locale.gettext("A %s got in the way of your photo.")
      tell(user, { text = string.format(text, monster:name(1)), kind = MsgType.warning })
      return "blocked"
    end
    if not is_center then return "past" end
    if scene.is_unreal(monster) then
      tell(user, { text = locale.gettext("Strange… there's nothing in the center of picture?") })
    end
    return "center"
  end
  if who then
    if is_center and who:is_hallucination() then
      local text = locale.gettext("Strange… %s's not visible on the picture?")
      tell(user, { text = string.format(text, who.name) })
    elseif not is_on_photo(opts.aim, opts.pos) then
      local text = locale.gettext("%s got in the way of your photo.")
      tell(user, { text = string.format(text, who.name), kind = MsgType.warning })
      return "blocked"
    elseif not is_center then
      return "past"
    end
    return "center"
  end
  return is_center and "center" or "none"
end

---Finds the tile that the camera catches on the way to `target`.
---@param user Character
---@param target TripointBubMs
---@return { pos: TripointBubMs, in_focus: boolean }
local find_subject = function(user, target)
  local here = user:bub_pos()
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
      tell(user, { text = locale.gettext("You have the wrong camera focus.") })
      in_focus = false
      aim = pos
    end
    local obstacle = find_obstacle(user, { pos = pos, aim = aim })
    if obstacle == "blocked" then return { pos = pos, in_focus = false } end
    if obstacle == "center" then return { pos = pos, in_focus = in_focus } end
  end
  return { pos = aim, in_focus = in_focus }
end

---The quality of a photo, which falls with the distance.
---@param user Character
---@param opts { camera: Item, distance: integer, in_focus: boolean }
---@return integer
local roll_quality = function(user, opts)
  local bonus = opts.camera:has_flag(flag_camera_pro) and gapi.rng(5, 10) or 0
  local quality = 20 - gapi.rng(opts.distance, opts.distance * 2) * 2 + bonus
  quality = math.max(0, math.min(5, quality))
  if user:is_blind() then quality = quality // 2 end
  return opts.in_focus and quality or math.max(0, quality - 1)
end

---The flash can blind those who are near.
---@param user Character
---@param opts { photo: PhotoDescription, distance: integer }
local flash = function(user, opts)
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
  tell(user, { text = string.format(locale.gettext("%s looks blinded."), scene.list(names)) })
end

---@param user Character
---@param photo PhotoDescription
---@return boolean
local is_selfie = function(user, photo)
  for _, who in ipairs(photo.characters) do
    if who:bub_pos() == user:bub_pos() then return true end
  end
  return false
end

---@param user Character
---@param camera Item
---@return integer
local take_photo = function(user, camera)
  local target = gapi.look_around()
  if not target then
    tell(user, { text = locale.gettext("Never mind.") })
    return 0
  end
  user:mod_moves(-50)
  gapi.sound({
    pos = user:bub_pos(),
    volume = "50 dB",
    category = "activity",
    text = locale.gettext("Click."),
    id = "tool",
    variant = "camera_shutter",
  })

  local subject = find_subject(user, target)
  local distance = assert(user:bub_pos():rl_dist(subject.pos))
  local quality = roll_quality(user, { camera = camera, distance = distance, in_focus = subject.in_focus })
  local photo = scene.describe({ from = user:bub_pos(), aim = subject.pos })

  local album = digital_media.get_album(camera)
  local list = photos.read_all(album, album_var)
  if list then
    table.insert(list, { quality = quality, name = photo.name, description = photo.description })
    photos.write(album, { name = album_var, list = list })
  end

  if is_selfie(user, photo) then
    if photo.name == scene.highlight(user.name) then
      tell(user, { text = locale.gettext("You took a selfie.") })
    else
      local name = photos.replace(photo.name, { find = user.name, by = locale.gettext("Yourself") })
      tell(user, { text = fill(locale.gettext("You took a selfie with %1$s."), name) })
    end
  else
    if user:is_blind() then
      tell(user, { text = string.format(locale.gettext("You took a photo of %s."), photo.name) })
    else
      local text = locale.gettext("You took a photo of %1$s. It is %2$s.")
      tell(user, { text = fill(text, photo.name, photos.quality_name(quality)) })
    end
    flash(user, { photo = photo, distance = distance })
  end
  if #photo.monsters > 0 then
    photos.save_monsters(user, { album = album, monsters = photo.monsters, quality = quality })
  end
  if list then digital_media.update_album(camera, #list) end
  return charges_to_use(camera)
end

---Whether the user can read the screen. Says so if not.
---@param user Character
---@return boolean
local can_see_screen = function(user)
  if not user:is_blind() then return true end
  tell(user, { text = locale.gettext("You can't see the camera screen, you're blind.") })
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
    { text = locale.gettext("Take a photo"), hotkey = "t", run = function() return take_photo(user, camera) end },
  }
  if album and has_photos then
    table.insert(actions, {
      text = locale.gettext("List photos"),
      hotkey = "l",
      run = function()
        photos.browse(user, photos.read_all(album, album_var) or {})
        return charges_to_use(camera)
      end,
    })
  end
  if album and has_monsters then
    table.insert(actions, {
      text = locale.gettext("Your collection of monsters"),
      hotkey = "m",
      run = function()
        if not can_see_screen(user) then return 0 end
        photos.browse_monsters(user, album)
        return charges_to_use(camera)
      end,
    })
  end
  if has_photos or has_monsters then
    table.insert(actions, {
      text = locale.gettext("Upload photos to memory card"),
      hotkey = "u",
      run = function()
        if not can_see_screen(user) then return 0 end
        return storage.export(user, { device = camera, file = album }) and charges_to_use(camera) or 0
      end,
    })
  else
    table.insert(actions, { text = locale.gettext("No photos in memory"), hotkey = "l", enable = false })
  end
  table.insert(actions, {
    text = locale.gettext("Wipe this camera's storage"),
    hotkey = "w",
    run = function() return storage.wipe_device(user, camera) and charges_to_use(camera) or 0 end,
  })
  return menus.run(actions, { text = locale.gettext("What to do with camera?") })
end

return { uses = { CAMERA = use_camera } }
