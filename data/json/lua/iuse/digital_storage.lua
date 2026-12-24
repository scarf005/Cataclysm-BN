-- What cameras and readers do with storage media.

local helpers = require("lua/iuse/helpers")
local name_of, tell = helpers.name_of, helpers.tell

local storage = {}

---@param user Character
---@param text string
storage.warn = function(user, text) tell(user, { text = text, kind = MsgType.info }) end
local warn = storage.warn

---Lets the player choose removable storage other than the device itself.
---@param device Item
---@param title string
---@return Item?
storage.choose = function(device, title)
  return gapi.choose_item({
    title = title,
    ---@param media Item
    filter = function(media) return media ~= device and digital_media.is_storage(media) end,
  })
end

---Copies the files of a device, or one of them, to storage that the player chooses. Returns whether it copied any.
---@param user Character
---@param opts { device: Item, file: Item? }
---@return boolean
storage.export = function(user, opts)
  if not user:is_avatar() then return false end
  local card = gapi.choose_item({
    title = locale.gettext("Choose storage media"),
    filter = digital_media.is_writable_storage,
  })
  if not card then return false end
  local copied = digital_media.upload(opts.device, { to = card, who = user, file = opts.file })
  if copied == 0 then
    warn(user, locale.gettext("You couldn't copy any files to that storage device."))
    return false
  end
  user:mod_moves(-200)
  local text =
    locale.vgettext("You copy %d file onto the storage device.", "You copy %d files onto the storage device.", copied)
  tell(user, { text = string.format(text, copied), kind = MsgType.good })
  return true
end

---@param user Character
---@param media Item
---@return boolean
local wipe = function(user, media)
  if not digital_media.wipe(media) then return false end
  user:mod_moves(-200)
  tell(user, { text = string.format(locale.gettext("You wipe the %s."), name_of(media)), kind = MsgType.good })
  return true
end

---@param user Character
---@param question string
---@return boolean
storage.confirm = function(user, question) return user:is_avatar() and gapi.query_yn(question) end

---Erases the device itself, if the player confirms.
---@param user Character
---@param device Item
---@return boolean
storage.wipe_device = function(user, device)
  local text = locale.gettext("Wipe %s?  All files and saved data on it will be deleted.")
  return storage.confirm(user, string.format(text, name_of(device))) and wipe(user, device)
end

---Erases storage that the player chooses.
---@param user Character
---@param device Item
---@return boolean
storage.wipe_media = function(user, device)
  if not user:is_avatar() then return false end
  local media = storage.choose(device, locale.gettext("Select storage media to wipe"))
  if not media then return false end
  if not digital_media.can_access(device, media) then
    warn(user, locale.gettext("This reader is not compatible with that storage device."))
    return false
  end
  local text = locale.gettext("Wipe %s?  All files and encrypted data on it will be deleted.")
  return storage.confirm(user, string.format(text, name_of(media))) and wipe(user, media)
end

return storage
