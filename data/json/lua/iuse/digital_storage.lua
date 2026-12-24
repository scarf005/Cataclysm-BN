-- What cameras and readers do with storage media.

require("lua/lib/methods")
local helpers = require("lua/iuse/helpers")

local storage = {}

---Lets the player choose removable storage other than the device itself.
---@param title string
---@return Item?
function Item:choose_other_storage(title)
  return gapi.choose_item({
    title = title,
    ---@param media Item
    filter = function(media) return media ~= self and digital_media.is_storage(media) end,
  })
end

---Copies the files of a device, or one of them, to storage that the player chooses. Returns whether it copied any.
---@param opts { device: Item, file: Item? }
---@return boolean
function Character:export_files(opts)
  if not self:is_avatar() then return false end
  local card = gapi.choose_item({
    title = locale.gettext("Choose storage media"),
    filter = digital_media.is_writable_storage,
  })
  if not card then return false end
  local copied = digital_media.upload(opts.device, { to = card, who = self, file = opts.file })
  if copied == 0 then
    self:tell({ kind = MsgType.info, text = locale.gettext("You couldn't copy any files to that storage device.") })
    return false
  end
  self:mod_moves(-200)
  local text =
    locale.vgettext("You copy %d file onto the storage device.", "You copy %d files onto the storage device.", copied)
  self:tell({ text = string.format(text, copied), kind = MsgType.good })
  return true
end

---@param media Item
---@return boolean
function Character:wipe_storage(media)
  if not digital_media.wipe(media) then return false end
  self:mod_moves(-200)
  self:tell({ text = string.format(locale.gettext("You wipe the %s."), media:full_name()), kind = MsgType.good })
  return true
end

---@param question string
---@return boolean
function Character:confirms(question) return self:is_avatar() and gapi.query_yn(question) end

---Erases the device itself, if the player confirms.
---@param device Item
---@return boolean
function Character:wipe_device(device)
  local text = locale.gettext("Wipe %s?  All files and saved data on it will be deleted.")
  return self:confirms(string.format(text, device:full_name())) and self:wipe_storage(device)
end

---Erases storage that the player chooses.
---@param device Item
---@return boolean
function Character:wipe_media(device)
  if not self:is_avatar() then return false end
  local media = device:choose_other_storage(locale.gettext("Select storage media to wipe"))
  if not media then return false end
  if not digital_media.can_access(device, media) then
    self:tell({ kind = MsgType.info, text = locale.gettext("This reader is not compatible with that storage device.") })
    return false
  end
  local text = locale.gettext("Wipe %s?  All files and encrypted data on it will be deleted.")
  return self:confirms(string.format(text, media:full_name())) and self:wipe_storage(media)
end

return storage
