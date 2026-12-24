-- Uses of the genome sampler and the genome workstation, by the id that items name in `use_action`.

require("lua/lib/methods")
local fill = require("lua/lib/text").fill
local menus = require("lua/iuse/menus")

local body_torso = BodyPartTypeId.new("torso")
local item_biomaterial = ItypeId.new("biomaterial")
local item_dna = ItypeId.new("dna")
local item_mutagen = ItypeId.new("mutagen")
local item_sample = ItypeId.new("digital_genome_sample")
local skill_firstaid = SkillId.new("firstaid")
-- Only organic matter grows.
local species_without_genome = {
  SpeciesTypeId.new("HALLUCINATION"),
  SpeciesTypeId.new("ROBOT"),
  SpeciesTypeId.new("ZOMBIE"),
  SpeciesTypeId.new("NETHER"),
  SpeciesTypeId.new("SKELETON"),
}

-- Names of the variables of a sample file.
local var_file = "DIGITAL_FILE_ID"
local var_monster = "specimen_sample"
local var_name = "specimen_name"
local var_progress = "specimen_sample_progress"

local uses = {}

---@class GenomeToolOptions
---@field moves integer
---@field charges_to_use integer

---@return GenomeToolOptions
local read_options = function(options)
  return { moves = options.moves or 100, charges_to_use = options.charges_to_use or 10 }
end

---How many scans a complete sample of this type needs. 0 if the type does not exist.
---@param kind MonsterTypeId
---@return integer
local sample_size = function(kind)
  if kind:is_null() or not kind:is_valid() then return 0 end
  local size = kind:obj().size --[[@as integer]]
  return size + 1
end

---@return MonsterTypeId
function Item:sampled_monster() return MonsterTypeId.new(self:get_var_str(var_monster, "")) end

---The name of the sampled monster in the current language. A personal name stays.
---@return string
function Item:specimen_name()
  local kind, stored = self:sampled_monster(), self:get_var_str(var_name, "")
  if kind:is_null() or not kind:is_valid() or stored:find(": ", 1, true) then return stored end
  return kind:obj():nname(1)
end

---@param progress integer
function Item:set_sample_progress(progress) self:set_var_str(var_progress, ("%d"):format(progress)) end

---Lets the player pick one of the items they carry. Nil if they cancel or no longer have it.
---@param params { user: Character, title: string, items: Item[] }
---@return Item?
local pick_carried = function(params)
  local names = {}
  for index, item in ipairs(params.items) do
    names[index] = item:display_name(1)
  end
  local picked = params.items[menus.pick(params.title, names) or 0]
  return picked and gapi.is_carrying(params.user, picked) and picked or nil
end

---@param user Character
---@param storage Item[]
---@return Item?
local pick_storage = function(user, storage)
  local title = locale.gettext("Store genome sample on which device?")
  return pick_carried({ user = user, title = title, items = storage })
end

---Whether the tool has this many charges. Tells the user if it does not.
---@param user Character
---@param charges integer
---@return boolean
function Item:has_power_for(user, charges)
  if self:units_sufficient(user, charges) then return true end
  local text = locale.gettext("There's not enough charge left in the %s.")
  user:tell({ kind = MsgType.info, text = fill(text, self:display_name(1)) })
  return false
end

---@param target Monster
---@return boolean
local can_be_cloned = function(target)
  if target:has_flag(MonsterFlag.CANT_CLONE) then return false end
  for _, species in ipairs(species_without_genome) do
    if target:in_species(species) then return false end
  end
  return true
end

uses.cloning_syringe = {
  read = read_options,
  use = function(params)
    local user, tool = params.user, params.item
    ---@type GenomeToolOptions
    local options = params.options
    if not tool:has_power_for(user, options.charges_to_use) then return 0 end
    local pos = gapi.choose_adjacent(locale.gettext("Select which creature?"))
    if not pos then return 0 end
    local target = gapi.get_monster_at(pos)
    if not target then
      user:tell({ kind = MsgType.info, text = locale.gettext("There's no creature there.") })
      return 0
    end

    local kind = target:get_type()
    local sample
    for _, file in ipairs(digital_media.get_genomes(user)) do
      if not sample and file:get_var_str(var_monster, "") == kind:str() then sample = file end
    end
    local storage
    if not sample then
      local devices = digital_media.get_genome_storage(user)
      if #devices == 0 then
        local text = locale.gettext("You need a USB drive or unencrypted SD card to store genetic data.")
        user:tell({ kind = MsgType.bad, text = text })
        return 0
      end
      storage = pick_storage(user, devices)
      if not storage then return 0 end
    end

    -- Even the unskilled may succeed, and even experts may fail.
    local chance = math.max(15, math.min(95, user:get_skill_level(skill_firstaid) * 10)) --[[@as integer]]
    user:mod_moves(-options.moves)
    target:apply_damage(user, body_torso:int_id(), 1, false)
    local tool_name = tool:display_name(1)
    if gapi.rng(1, 100) > chance then
      local text = locale.gettext("The %s emits a loud error beep!  You failed to gather a sufficient sample.")
      user:tell({ kind = MsgType.bad, text = fill(text, tool_name) })
      gapi.sound({
        pos = params.pos,
        volume = "50 dB",
        category = "alarm",
        text = locale.gettext("beep!"),
        id = "misc",
        variant = "beep",
      })
      return options.charges_to_use
    end

    if not can_be_cloned(target) then
      local text = locale.gettext("The %s emits two error beeps.  This creature can't provide a valid sample.")
      user:tell({ kind = MsgType.info, text = fill(text, tool_name) })
      return 0
    end
    if target:get_value("genome_scanned") == "true" then
      local text = locale.gettext("That creature's genome has already been scanned.")
      user:tell({ kind = MsgType.info, text = text })
      return 0
    end
    target:set_value("genome_scanned", "true")
    gapi.learn_creature_type(user, kind)
    local text = locale.gettext("The %s beeps softly.  You successfully gathered a sample from the %s!")
    user:tell({ kind = MsgType.good, text = fill(text, tool_name, target:name(1)) })

    local size = math.max(1, sample_size(kind))
    local progress = 1
    if sample then
      progress = math.floor(sample:get_var_num(var_progress, 0)) + 1
      if progress > size then
        user:tell({ text = locale.gettext("Sample is already complete.") })
        return options.charges_to_use
      end
      sample:set_sample_progress(progress)
      -- Its content changed, so it is a new file to other devices.
      sample:erase_var(var_file)
    else
      local file = gapi.create_item(item_sample, -1)
      file:set_var_str(var_monster, kind:str())
      file:set_var_str(var_name, target:name(1))
      file:set_sample_progress(progress)
      assert(storage):put_in(file)
    end
    if sample or size > 1 then
      local report = fill(locale.gettext("Progress: %d/%d for genome sample."), progress, size)
      user:tell({ kind = MsgType.info, text = report })
    end
    if progress == size then user:tell({ kind = MsgType.good, text = locale.gettext("Sample is complete.") }) end
    return options.charges_to_use
  end,
}

---@param sample Item
local examine = function(sample)
  local size_names = {
    [MonsterSize.TINY] = locale.gettext("TINY"),
    [MonsterSize.SMALL] = locale.gettext("SMALL"),
    [MonsterSize.MEDIUM] = locale.gettext("MEDIUM"),
    [MonsterSize.LARGE] = locale.gettext("LARGE"),
    [MonsterSize.HUGE] = locale.gettext("HUGE"),
  }
  local kind = sample:sampled_monster():obj()
  local text =
    locale.gettext("Examination Results:\n\nSample Name: %s\nSize Class: %s\nWeight: %.0fkg\nVolume: %.0fl")
  gapi.popup(
    fill(
      text,
      sample:specimen_name(),
      size_names[kind.size] or locale.gettext("UNKNOWN"),
      kind.weight:to_kilogram(),
      kind.volume:to_liter()
    )
  )
end

---Picks one of the monsters that a type can upgrade to, by their weights.
---@param entries MonsterGroupEntry[]
---@return MonsterTypeId?
local roll_upgrade = function(entries)
  local total = 0
  for _, entry in ipairs(entries) do
    total = total + entry.frequency
  end
  local roll = gapi.rng(1, total)
  for _, entry in ipairs(entries) do
    roll = roll - entry.frequency
    if roll <= 0 then return entry.name end
  end
end

---@param user Character
---@param sample Item
---@return boolean used Whether it took materials
local research_upgrade = function(user, sample)
  local group = sample:sampled_monster():obj().upgrade_group
  local entries = group:is_null() and {} or group:obj().monsters
  if #entries == 0 then
    gapi.popup(
      locale.gettext(
        "A message pops up on the genome editor indicating there are no further mutations possible for this sample."
      )
    )
    return false
  end
  local question = locale.gettext("This will use up 1 unit of mutagen and 1 unit of biomaterial.  Are you sure?")
  if not gapi.query_yn(question) then return false end
  local kind = roll_upgrade(entries)
  if not kind or not gapi.is_carrying(user, sample) then return false end
  user:use_charges(item_mutagen, 1)
  user:use_charges(item_biomaterial, 1)
  if gapi.rng(1, 100) < 80 then
    user:tell({ kind = MsgType.bad, text = locale.gettext("The research produced no result.") })
    return true
  end
  local name = kind:obj():nname(1)
  user:tell({ kind = MsgType.info, text = fill(locale.gettext("The research produced a viable %s sample!"), name) })
  sample:set_var_str(var_monster, kind:str())
  sample:set_var_str(var_name, name)
  sample:set_sample_progress(sample_size(kind))
  sample:erase_var(var_file)
  return true
end

---Devices that do not hold this file yet.
---@param user Character
---@param sample Item
---@return Item[]
local devices_without = function(user, sample)
  local file_id = sample:get_var_str(var_file, "")
  local devices = {}
  for _, device in ipairs(digital_media.get_genome_storage(user)) do
    local has_file = false
    for _, file in ipairs(device:get_contents()) do
      if file:get_var_str(var_file, "") == file_id then has_file = true end
    end
    if not has_file then table.insert(devices, device) end
  end
  return devices
end

---@param user Character
---@param sample Item
local produce_dna = function(user, sample)
  user:use_charges(item_biomaterial, 1)
  user:tell({ text = fill(locale.gettext("You produce a unit of %s DNA."), sample:specimen_name()) })
  local dna = gapi.create_item(item_dna, 1)
  dna:set_var_str(var_monster, sample:get_var_str(var_monster, ""))
  dna:set_var_str(var_name, sample:get_var_str(var_name, ""))
  gapi.handle_all_liquid(dna, gapi.get_option_int("PICKUP_RANGE"))
end

uses.dna_editor = {
  read = read_options,
  use = function(params)
    local user = params.user
    local charges = params.options.charges_to_use
    if not params.item:has_power_for(user, charges) then return 0 end
    local complete = {}
    for _, sample in ipairs(digital_media.get_genomes(user)) do
      local size = sample_size(sample:sampled_monster())
      if size > 0 and sample:get_var_num(var_progress, 0) >= size then table.insert(complete, sample) end
    end
    if #complete == 0 then
      gapi.popup(locale.gettext("You have no complete genome sample files."))
      return 0
    end
    local title = locale.gettext("Select specimen sample:")
    local sample = pick_carried({ user = user, title = title, items = complete })
    if not sample then return 0 end

    local devices = devices_without(user, sample)
    local has_material = user:has_charges(item_biomaterial, 1)
    return menus.run({
      text = fill(locale.gettext("What to do with the %s?"), sample:display_name(1)),
      actions = {
        {
          text = locale.gettext("Examine sample"),
          hotkey = "e",
          run = function()
            examine(sample)
            return 0
          end,
        },
        {
          text = locale.gettext("Research upgrade"),
          hotkey = "i",
          enable = has_material and user:has_charges(item_mutagen, 1),
          run = function() return research_upgrade(user, sample) and charges or 0 end,
        },
        {
          text = locale.gettext("Copy sample file"),
          hotkey = "c",
          enable = #devices > 0,
          run = function()
            local device = pick_storage(user, devices)
            if not device or not gapi.is_carrying(user, sample) then return 0 end
            device:put_in(sample:copy())
            local text = locale.gettext("You copy the genome sample file to the %s.")
            user:tell({ text = fill(text, device:display_name(1)) })
            return charges
          end,
        },
        {
          text = locale.gettext("Produce DNA"),
          hotkey = "p",
          enable = has_material,
          run = function()
            produce_dna(user, sample)
            return charges
          end,
        },
      },
    })
  end,
}

return uses
