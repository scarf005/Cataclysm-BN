-- Tablets, laptops and phones that keep digital files.

require("lua/lib/methods")
local helpers = require("lua/iuse/helpers")
local menus = require("lua/iuse/menus")
local photos = require("lua/iuse/photos")
local storage = require("lua/iuse/digital_storage")
local one_in = helpers.one_in

local bionic_eye_optic = BionicDataId.new("bio_eye_optic")
local effect_contacts = EffectTypeId.new("contacts")
local flag_digital_music = JsonFlagId.new("DIGITAL_MUSIC")
local flag_encrypted = JsonFlagId.new("MC_ENCRYPTED")
local flag_fix_farsight = JsonFlagId.new("FIX_FARSIGHT")
local flag_has_data = JsonFlagId.new("MC_HAS_DATA")
local morale_music = MoraleTypeDataId.new("morale_music")
local skill_computer = SkillId.new("computer")
local trait_hyperopic = MutationBranchId.new("HYPEROPIC")
local trait_illiterate = MutationBranchId.new("ILLITERATE")

local reader_photos = "EIPC_EXTENDED_PHOTOS"
local reader_monsters = "EINK_MONSTER_PHOTOS"
local camera_photos = "CAMERA_EXTENDED_PHOTOS"
local old_camera_photos = "CAMERA_NPC_PHOTOS"

local readers = {}

---The files of a device that pass a test.
---@param test fun(file: Item): boolean
---@return Item[]
function Item:find_files(test)
  local files = {}
  for _, file in ipairs(self:get_contents()) do
    if test(file) then table.insert(files, file) end
  end
  return files
end

---@param title string
---@param files Item[]
---@return Item?
local pick_file = function(title, files)
  local labels = {}
  for index, file in ipairs(files) do
    labels[index] = file:display_name(1)
  end
  local index = menus.pick(title, labels)
  return index and files[index]
end

---Whether the user can read a screen. Says what is missing if not.
---@return boolean
function Character:can_read_screen()
  if self:has_trait(trait_illiterate) then
    self:tell({ kind = MsgType.info, text = locale.gettext("You cannot read a computer screen.") })
    return false
  end
  local any_body_part = BodyPartTypeIntId.new(BodyPartTypeId.NULL_ID())
  local has_help = self:worn_with_flag(flag_fix_farsight, any_body_part)
    or self:has_effect(effect_contacts)
    or self:has_bionic(bionic_eye_optic)
  if self:has_trait(trait_hyperopic) and not has_help then
    self:tell({ kind = MsgType.info, text = locale.gettext("You'll need to put on reading glasses before you can see the screen.") })
    return false
  end
  return true
end

---@param media Item
---@return boolean
function Item:copy_photos_from(media)
  if not media:has_var("MC_EXTENDED_PHOTOS") then return false end
  local new = media:read_photos("MC_EXTENDED_PHOTOS")
  local old = self:read_photos(reader_photos)
  if not new or not old then return false end
  self:write_photos({ name = reader_photos, list = photos.join(old, new) })
  return true
end

---@param media Item
---@return boolean
function Item:copy_monsters_from(media)
  local new = media:get_var_str("MC_MONSTER_PHOTOS", "")
  if new == "" then return false end
  local collection = self:get_var_str(reader_monsters, "")
  for type, quality in new:gmatch("([^,]+),(%-?%d+)") do
    collection = photos.note_monster({ collection = collection, type = type, quality = assert(math.tointeger(tonumber(quality))) })
  end
  self:set_var_str(reader_monsters, collection)
  return true
end

---Copies everything on storage media to the reader.
---@param opts { reader: Item, media: Item }
function Character:download_media(opts)
  local reader, media = opts.reader, opts.media
  if not digital_media.can_access(reader, media) then
    self:tell({ kind = MsgType.info, text = locale.gettext("This reader is not compatible with that storage device.") })
    return
  end
  local copied = digital_media.download(reader, { from = media, who = self })
  if copied > 0 then
    local text =
      locale.vgettext("You copy %d digital file onto the tablet.", "You copy %d digital files onto the tablet.", copied)
    self:tell({ text = string.format(text, copied), kind = MsgType.good })
  end
  local has_photos = reader:copy_photos_from(media)
  if has_photos then
    self:tell({ text = locale.gettext("You have downloaded your photos."), kind = MsgType.good })
  end
  local has_monsters = reader:copy_monsters_from(media)
  if has_monsters then
    self:tell({ text = locale.gettext("You have updated your monster collection."), kind = MsgType.good })
  end
  if not media:has_flag(flag_encrypted) then media:set_var_str("DIGITAL_INITIALIZED", "1") end
  if copied == 0 and not has_photos and not has_monsters then
    self:tell({ kind = MsgType.info, text = locale.gettext("This storage device does not contain any new data.") })
  end
end

---@param file Item
function Character:read_file(file)
  if self:is_avatar() then gapi.read(file) end
end

function Item:show_saved_text()
  gapi.show_text({ title = self:display_name(1), text = gapi.get_item_text(self, { "description" }) })
end

---@param opts { title: string, recipes: RecipeId[], decorated: boolean }
local show_recipes = function(opts)
  local labels = {}
  for index, recipe in ipairs(opts.recipes) do
    labels[index] = recipe:obj():result_name(opts.decorated)
  end
  menus.pick(opts.title, labels)
end

---@param file Item
---@return MenuAction
function Character:get_listen_action(file)
  local wait = digital_media.get_music_cooldown(self, file)
  local is_ready = wait <= TimeDuration.from_turns(0)
  local reason = nil
  if file.charges <= 0 then
    reason = locale.gettext("This collection contains no music.")
  elseif not is_ready then
    reason = string.format(locale.gettext("Available in %s."), tostring(wait))
  end
  return { text = locale.gettext("Listen"), hotkey = "m", enable = reason == nil, reason = reason }
end

---What the player can do with a file.
---@param opts { reader: Item, file: Item }
---@return MenuAction[]
function Character:get_file_actions(opts)
  local reader, file = opts.reader, opts.file
  ---@type MenuAction[]
  local actions = {}
  ---Adds an action. Browsing a file costs the same whatever the player does, so it returns no charges.
  ---@param action MenuAction
  ---@param run fun()
  local add = function(action, run)
    action.run = function()
      run()
      return 0
    end
    table.insert(actions, action)
  end
  if digital_media.has_saved_text(file) then
    add({ text = locale.gettext("Read saved text"), hotkey = "t" }, function() file:show_saved_text() end)
  end
  if file:is_book() then
    add({ text = locale.gettext("Study"), hotkey = "r" }, function() self:read_file(file) end)
  end
  for _, use in ipairs(gapi.get_item_uses(self, file)) do
    add(
      { text = use.name, enable = use.usable, reason = use.reason },
      function() gapi.invoke_item(self, { item = file, action = use.id }) end
    )
  end
  if file:has_flag(flag_digital_music) then
    add(self:get_listen_action(file), function() digital_media.listen(self, { reader = reader, file = file }) end)
  end
  local recipes = digital_media.get_recipes(file)
  if #recipes > 0 then
    add(
      { text = locale.gettext("View recipes"), hotkey = "v" },
      function() show_recipes({ title = locale.gettext("Recipes in file:"), recipes = recipes, decorated = false }) end
    )
  end
  if file:get_var_str(camera_photos, "") ~= "" or file:get_var_str(old_camera_photos, "") ~= "" then
    add(
      { text = locale.gettext("Browse captured photos"), hotkey = "p" },
      function() self:browse_photos(file:read_all_photos(camera_photos) or {}) end
    )
  end
  if file:get_var_str("CAMERA_MONSTER_PHOTOS", "") ~= "" then
    add(
      { text = locale.gettext("Your collection of monsters"), hotkey = "z" },
      function() self:browse_monster_photos(file) end
    )
  end
  add({ text = locale.gettext("Delete file"), hotkey = "d" }, function()
    local name = file:display_name(1)
    if not self:confirms(string.format(locale.gettext("Delete %s from this device?"), name)) then return end
    file:detach()
    self:tell({ kind = MsgType.info, text = string.format(locale.gettext("You delete %s from the device."), name) })
  end)
  add(
    { text = locale.gettext("Copy to storage media"), hotkey = "c" },
    function() self:export_files({ device = reader, file = file }) end
  )
  return actions
end

---@param reader Item
function Character:browse_files(reader)
  local files = reader:find_files(digital_media.is_file)
  if #files == 0 then
    self:tell({ kind = MsgType.info, text = locale.gettext("There are no digital files on this device.") })
    return
  end
  local labels = {}
  for index, file in ipairs(files) do
    labels[index] = file:tname(1, false, 0)
  end
  local file = files[menus.pick(locale.gettext("Files on device:"), labels) or 0]
  if not file then return end
  menus.run({
    actions = self:get_file_actions({ reader = reader, file = file }),
    text = file:get_type():obj():get_description(1),
    title = file:display_name(1),
  })
end

---@param reader Item
function Character:delete_from_media(reader)
  if not self:is_avatar() then return end
  local media = reader:choose_other_storage(locale.gettext("Select storage media"))
  if not media then return end
  if not digital_media.can_access(reader, media) then
    self:tell({ kind = MsgType.info, text = locale.gettext("This reader is not compatible with that storage device.") })
    return
  end
  digital_media.initialize(media)
  if media:has_flag(flag_encrypted) then
    self:tell({ kind = MsgType.info, text = locale.gettext("This storage device is encrypted.") })
    return
  end
  local files = media:find_files(digital_media.is_file)
  if #files == 0 then
    self:tell({ kind = MsgType.info, text = locale.gettext("There are no digital files on this device.") })
    return
  end
  local file = pick_file(locale.gettext("Files on storage media:"), files)
  if not file then return end
  local name = file:display_name(1)
  if not self:confirms(string.format(locale.gettext("Delete %s from this storage device?"), name)) then
    return
  end
  file:detach()
  self:tell({ kind = MsgType.info, text = string.format(locale.gettext("You delete %s from the storage device."), name) })
end

---Every recipe on the reader once, with those that old versions saved in a variable.
---@return RecipeId[]
function Item:get_saved_recipes()
  local recipes, known = {}, {}
  ---@param recipe RecipeId
  local add = function(recipe)
    if known[recipe:str()] or not recipe:is_valid() then return end
    known[recipe:str()] = true
    table.insert(recipes, recipe)
  end
  for _, file in ipairs(self:find_files(digital_media.is_file)) do
    for _, recipe in ipairs(digital_media.get_recipes(file)) do
      add(recipe)
    end
  end
  for id in self:get_var_str("EIPC_RECIPES", ""):gmatch("[^,]+") do
    add(RecipeId.new(id))
  end
  table.sort(recipes, function(a, b) return a:str() < b:str() end)
  return recipes
end

---The photos of the reader itself, behind those in its files.
---@return Photo[]
function Item:get_saved_photos()
  local all = self:read_all_photos(reader_photos) or {}
  for _, file in ipairs(self:find_files(digital_media.is_file)) do
    for _, name in ipairs({ camera_photos, old_camera_photos }) do
      all = photos.join(file:read_photos(name) or {}, all)
    end
  end
  return all
end

---@param reader Item
function Character:download_from_media(reader)
  self:mod_moves(-200)
  local media = self:is_avatar() and reader:choose_other_storage(locale.gettext("Insert storage media"))
  if not media then
    self:tell({ kind = MsgType.info, text = locale.gettext("You do not have that item!") })
    return
  end
  digital_media.initialize(media)
  if media:has_flag(flag_encrypted) then
    self:tell({ kind = MsgType.info, text = locale.gettext("This storage device is encrypted.") })
  elseif not media:has_flag(flag_has_data) and #media:get_contents() == 0 then
    self:tell({ kind = MsgType.info, text = locale.gettext("This storage device does not contain any new data.") })
  else
    self:download_media({ reader = reader, media = media })
  end
end

---@param reader Item
---@return integer
function Character:encrypt_media(reader)
  local media = self:is_avatar() and reader:choose_other_storage(locale.gettext("Insert storage media"))
  if not media then return 0 end
  if digital_media.set_encrypted(media, true) then
    self:mod_moves(-200)
    self:tell({ text = string.format(locale.gettext("You encrypt the %s."), media:full_name()), kind = MsgType.good })
  end
  return reader:charges_per_use()
end

---@param opts { reader: Item, media: Item }
function Character:try_decrypt(opts)
  local media = opts.media
  self:practice(skill_computer, gapi.rng(2, 5), 99, false)
  local roll = gapi.roll_decryption(self, {})
  if roll > 0 then
    self:practice(skill_computer, gapi.rng(5, 10), 99, false)
    local text = locale.gettext("You successfully decrypted content on %s!")
    self:tell({ text = string.format(text, media:full_name()), kind = MsgType.good })
    digital_media.set_encrypted(media, false)
    self:download_media(opts)
  elseif roll > -10 or one_in(5) then
    self:tell({ text = string.format(locale.gettext("You failed to decrypt the %s."), media:full_name()) })
  else
    self:tell({
      text = locale.gettext("You tripped the firmware protection, and the card deleted its data!"),
      kind = MsgType.bad,
    })
    media:clear_vars()
    media:clear_items()
    media:unset_flag(flag_encrypted)
    media:set_var_str("DIGITAL_INITIALIZED", "1")
  end
end

---@param reader Item
function Character:decrypt_media(reader)
  self:mod_moves(-200)
  local media = self:is_avatar() and reader:choose_other_storage(locale.gettext("Insert storage media"))
  if not media then
    self:tell({ kind = MsgType.info, text = locale.gettext("You do not have that item!") })
    return
  end
  digital_media.initialize(media)
  if not media:has_flag(flag_encrypted) then
    self:tell({ kind = MsgType.info, text = locale.gettext("This storage device is not encrypted.") })
    return
  end
  local is_hopeless = gapi.roll_decryption(self, { best = true }) <= 0
  if
    is_hopeless
    and not gapi.query_yn(
      locale.gettext(
        "Your computer skill and intelligence are too low to ever decrypt this, and a failed try can erase it.  Try anyway?"
      )
    )
  then
    return
  end
  self:try_decrypt({ reader = reader, media = media })
end

---@param reader Item
function Character:scan_book(reader)
  if not self:is_avatar() then return end
  local book = gapi.choose_item({
    title = locale.gettext("Scan which book or text?"),
    filter = digital_media.is_scannable,
  })
  if book then digital_media.start_scan(self, { reader = reader, book = book }) end
end

---The menu of a tablet, laptop or phone.
---@param reader Item
---@return integer
function Character:use_computer(reader)
  local cost = reader:charges_per_use()
  ---Makes an action cost a charge whatever comes of it.
  ---@param run fun()
  ---@return fun(): integer
  local paid = function(run)
    return function()
      run()
      return cost
    end
  end
  ---Makes an action cost a charge only if it worked.
  ---@param run fun(): boolean
  ---@return fun(): integer
  local paid_if_done = function(run)
    return function() return run() and cost or 0 end
  end

  ---@type MenuAction[]
  local actions = {}
  local recipes = reader:get_saved_recipes()
  if #recipes > 0 or reader:get_var_str("EIPC_RECIPES", "") ~= "" then
    table.insert(actions, {
      text = locale.gettext("View recipes"),
      hotkey = "r",
      run = paid(function()
        self:mod_moves(-50)
        show_recipes({ title = locale.gettext("List recipes:"), recipes = recipes, decorated = true })
      end),
    })
  end
  local books = reader:find_files(function(file) return file:is_book() and digital_media.is_file(file) end)
  table.insert(actions, {
    text = #books > 0 and locale.gettext("Read books") or locale.gettext("No books on device"),
    hotkey = "b",
    enable = #books > 0,
    run = paid(function()
      local book = pick_file(locale.gettext("Books on device:"), books)
      if book then self:read_file(book) end
    end),
  })
  local albums = reader:find_files(function(file) return file:has_var(camera_photos) or file:has_var(old_camera_photos) end)
  if #albums > 0 or reader:get_var_str(reader_photos, "") ~= "" then
    table.insert(actions, {
      text = locale.gettext("Camera photos"),
      hotkey = "l",
      run = paid(function() self:browse_photos(reader:get_saved_photos()) end),
    })
  end
  local has_monsters = #digital_media.get_monster_photos(reader) > 0
  local rest = {
    {
      text = has_monsters and locale.gettext("Your collection of monsters")
        or locale.gettext("Collection of monsters is empty"),
      hotkey = "y",
      enable = has_monsters,
      run = paid(function() self:browse_monster_photos(reader) end),
    },
    {
      text = locale.gettext("Browse digital files"),
      hotkey = "f",
      run = paid(function() self:browse_files(reader) end),
    },
    {
      text = locale.gettext("Scan book or text"),
      hotkey = "a",
      run = function()
        self:scan_book(reader)
        return 0
      end,
    },
    {
      text = locale.gettext("Download data from storage media"),
      hotkey = "w",
      run = paid(function() self:download_from_media(reader) end),
    },
    {
      text = locale.gettext("Copy files to storage media"),
      hotkey = "e",
      enable = #reader:find_files(digital_media.is_file) > 0,
      run = paid_if_done(function() return self:export_files({ device = reader }) end),
    },
    {
      text = locale.gettext("Delete files from storage media"),
      hotkey = "x",
      run = paid(function() self:delete_from_media(reader) end),
    },
    {
      text = locale.gettext("Wipe storage media"),
      hotkey = "z",
      run = paid_if_done(function() return self:wipe_media(reader) end),
    },
    {
      text = locale.gettext("Wipe this device's storage"),
      hotkey = "v",
      run = paid_if_done(function() return self:wipe_device(reader) end),
    },
    {
      text = locale.gettext("Encrypt storage media"),
      hotkey = "s",
      run = function() return self:encrypt_media(reader) end,
    },
  }
  for _, action in ipairs(rest) do
    table.insert(actions, action)
  end
  local can_decrypt = self:get_skill_level(skill_computer) > 2
  table.insert(actions, {
    text = can_decrypt and locale.gettext("Decrypt storage media")
      or locale.gettext("Decrypt storage media (low skill)"),
    hotkey = "d",
    enable = can_decrypt,
    run = paid(function() self:decrypt_media(reader) end),
  })
  return menus.run({ actions = actions, text = locale.gettext("Choose menu option:") })
end

---@param tablet Item
---@return integer
function Character:load_from_sd(tablet)
  if not self:is_avatar() then return 0 end
  local card = gapi.choose_item({
    title = locale.gettext("Select SD card"),
    ---@param media Item
    filter = function(media) return digital_media.is_storage(media) and digital_media.can_access(tablet, media) end,
  })
  if not card then return 0 end
  local copied = digital_media.download(tablet, { from = card, who = self, only_reading_material = true })
  if copied == 0 then
    self:tell({ kind = MsgType.info, text = locale.gettext("That SD card has no new books or saved text.") })
    return 0
  end
  local text = locale.vgettext(
    "You load %d book or saved text file onto the tablet.",
    "You load %d books or saved text files onto the tablet.",
    copied
  )
  self:tell({ text = string.format(text, copied), kind = MsgType.good })
  self:mod_moves(-200)
  return tablet:charges_per_use()
end

---@param opts { tablet: Item, file: Item }
---@return integer
function Character:use_tablet_file(opts)
  local file, cost = opts.file, opts.tablet:charges_per_use()
  local name = file:display_name(1)
  return menus.run({ actions = {
    {
      text = file:is_book() and locale.gettext("Read book") or locale.gettext("Read saved text"),
      hotkey = "r",
      run = function()
        if file:is_book() then
          self:read_file(file)
        else
          gapi.popup(gapi.get_item_text(file, { "description" }))
        end
        return cost
      end,
    },
    {
      text = locale.gettext("Delete file"),
      hotkey = "d",
      run = function()
        if not self:confirms(string.format(locale.gettext("Delete %s from the tablet?"), name)) then
          return 0
        end
        file:detach()
        self:mod_moves(-200)
        self:tell({ kind = MsgType.info, text = string.format(locale.gettext("You delete %s from the tablet."), name) })
        return cost
      end,
    },
  }, text = "", title = name })
end

---The menu of an e-ink tablet, which only shows books and text.
---@param tablet Item
---@return integer
function Character:use_tablet(tablet)
  local files = tablet:find_files(digital_media.is_reading_material)
  ---@type MenuAction[]
  local actions = {}
  for _, file in ipairs(files) do
    table.insert(actions, {
      text = file:display_name(1),
      run = function() return self:use_tablet_file({ tablet = tablet, file = file }) end,
    })
  end
  table.insert(actions, {
    text = locale.gettext("Load books and saved text from SD card"),
    hotkey = "l",
    run = function() return self:load_from_sd(tablet) end,
  })
  local text = #files > 0 and locale.gettext("Books and saved text on the tablet:")
    or locale.gettext("The tablet has no books or saved text.")
  return menus.run({ actions = actions, text = text })
end

---@return boolean
function Item:is_reading_tablet() return self:get_var_str("digital_reader_mode", "") == "books_and_snippets" end

---@param params ItemUseParams
---@return integer
local use_reader = function(params)
  local user, reader = params.user, params.item
  digital_media.initialize(reader)
  if user:is_mounted() then
    user:tell({ kind = MsgType.info, text = locale.gettext("You cannot do that while mounted.") })
    return 0
  end
  if user:is_npc() then return 0 end
  if reader:is_reading_tablet() then return user:use_tablet(reader) end
  if user:is_underwater() then
    user:tell({ kind = MsgType.info, text = locale.gettext("You can't do that while underwater.") })
    return 0
  end
  if not user:can_read_screen() then return 0 end
  digital_media.record_genome_samples(user, reader)
  return user:use_computer(reader)
end

---Lets the user hear the music that is selected on a reader, if there is any.
---@param opts { reader: Item, pos: TripointBubMs, volume: string }
function Character:play_selected_music(opts)
  local reader = opts.reader
  if digital_media.get_selected_music(reader).songs == 0 and not digital_media.select_music(self, reader) then
    return
  end
  -- The more varied the music, the better the mood that it can give.
  local best = math.max(digital_media.get_selected_music(reader).morale_cap, self:get_morale(morale_music))
  gapi.play_music(self, { pos = opts.pos, volume = opts.volume, max_morale = best })
end

---Plays music on readers of old saves, which have no item for that.
---@param params ItemUseParams
local play_on_reader = function(params)
  local user, reader = params.user, params.item
  digital_media.initialize(reader)
  if reader:is_reading_tablet() then return end
  if reader:get_type():obj():can_use("MP3_ON") or reader:get_var_str("EIPC_MUSIC_ON", "") == "" then return end
  if reader:ammo_remaining() <= 0 then
    reader:deactivate()
    reader:erase_var("EIPC_MUSIC_ON")
    user:tell({ kind = MsgType.info, text = locale.gettext("Tablet's batteries are dead.") })
    return
  end
  if gapi.once_every(TimeDuration.from_minutes(5)) then reader:ammo_consume(1, user:bub_pos()) end
  user:play_selected_music({ reader = reader, pos = params.pos, volume = "60 dB" })
end

---@type table<string, IuseFunctionTable>
readers.uses = { EINKTABLETPC = { use = use_reader, on_tick = play_on_reader } }

return readers
