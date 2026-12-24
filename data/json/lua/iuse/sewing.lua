-- The use that puts mods on clothes and takes them off, by the id that items name in `use_action`.

require("lua/lib/methods")
require("lua/iuse/inscriptions")
local fill = require("lua/iuse/helpers").fill
local menus = require("lua/iuse/menus")
local options_lib = require("lua/iuse/read_options")
local dice = require("lua/lib/random").dice

-- What one level of damage is, in the units of `Item:mod_damage`.
local damage_level = 1000
local flag_oversize = JsonFlagId.new("OVERSIZE")
local flag_resized_large = JsonFlagId.new("resized_large")
local flag_resized_small = JsonFlagId.new("resized_small")
local flag_undersize = JsonFlagId.new("UNDERSIZE")
local flag_varsize = JsonFlagId.new("VARSIZE")

local uses = {}

---@class SewOptions
---@field materials string[] What the clothes have to be made of.
---@field clothing_mods string[]
---@field skill string

---@class SewingJob
---@field cloth Item
---@field tool Item
---@field options SewOptions
---@field items_needed integer
---@field charges_needed integer Enough to lose some on a bad roll.

---The clothing mod with an id.
---@param id string
---@return ClothingMod?
local find_mod = function(id)
  for _, mod in ipairs(gapi.get_clothing_mods()) do
    if mod.id == id then return mod end
  end
end

---How many clothing mods an item has.
---@return integer
function Item:count_clothing_mods()
  local count = 0
  for _, mod in ipairs(gapi.get_clothing_mods()) do
    if self:has_own_flag(mod.flag) then count = count + 1 end
  end
  return count
end

---Whether a restricted mod fits on this kind of clothes.
---@param mod ClothingMod
---@return boolean
function Item:accepts_clothing_mod(mod)
  if not mod.restricted then return true end
  local flag = mod.flag
  if flag == flag_resized_large and self:has_flag(flag_varsize) and not self:has_flag(flag_oversize) then return true end
  if flag == flag_resized_small and self:has_flag(flag_oversize) and not self:has_flag(flag_undersize) then return true end
  local armor = self:get_type():obj():slot_armor()
  for _, valid in ipairs(armor and armor.valid_mods or {}) do
    if valid == flag:str() or valid == mod.id then return true end
  end
  return false
end

---What a mod takes. Some take what repairs the clothes.
---@param mod ClothingMod
---@param job SewingJob
---@return ItypeId
local material_for = function(mod, job)
  if mod.use_base_material then
    for _, material in ipairs(job.cloth:made_of()) do
      local patch = material:obj():repaired_with()
      if not patch:is_null() then
        for _, workable in ipairs(job.options.materials) do
          if material:str() == workable then return patch end
        end
      end
    end
  end
  return mod.item
end

---Why a mod cannot be put on or taken off. Nil if it can.
---@param opts { mod: ClothingMod, job: SewingJob, result: Item }
---@return string?
function Character:sewing_obstacle(opts)
  local mod, job = opts.mod, opts.job
  local cloth = job.cloth
  local worn_too_tight = self:is_worn(cloth) and not self:can_wear(opts.result, false)
  if cloth:has_own_flag(mod.flag) then
    if not worn_too_tight then return end
    return fill(locale.gettext("Can't %s while wearing it"), locale.lower_first(locale.gettext(mod.destroy_prompt)))
  end

  local work = locale.lower_first(locale.gettext(mod.implement_prompt))
  local resizes = mod.flag == flag_resized_large or mod.flag == flag_resized_small
  if not cloth:accepts_clothing_mod(mod) then
    --~ %1$s: modification desc, %2$s: mod name
    return fill(locale.gettext("Can't %1$s (incompatible with %2$s)"), work, cloth:tname(1, false, 0))
  elseif resizes and (cloth:has_flag(flag_resized_large) or cloth:has_flag(flag_resized_small)) then
    --~ %1$s: modification desc
    return fill(locale.gettext("Can't %1$s (already resized)"), work)
  elseif job.tool:ammo_remaining() < job.charges_needed then
    --~ %1$s: modification desc, %2$d: number of charges needed
    return fill(locale.gettext("Can't %1$s (need %2$d charges loaded)"), work, job.charges_needed)
  end
  local material = material_for(mod, job)
  if not self:crafting_inventory():has_item_or_charges(material, job.items_needed) then
    --~ %1$s: modification desc, %2$d: number of items needed, %3$s: items needed
    local text = locale.gettext("Can't %1$s (need %2$d %3$s)")
    return fill(text, work, job.items_needed, material:obj():get_name(job.items_needed))
  end
  if worn_too_tight then return fill(locale.gettext("Can't %s while wearing it"), work) end
end

---One line of a comparison, green if the change is for the better.
---@param opts { label: string, before: string, after: string, change: number }
---@return string
local compare = function(opts)
  local line = ("%s: %s->%s"):format(opts.label, opts.before, opts.after)
  if opts.change == 0 then return line .. "\n" end
  local color = opts.change > 0 and "light_green" or "red"
  return ("<color_%s>%s</color>\n"):format(color, line)
end

---How the clothes protect now and with the change.
---@param opts { before: Item, after: Item, user: Character }
---@return string
local compare_clothes = function(opts)
  local before, after = opts.before:armor_stats(opts.user), opts.after:armor_stats(opts.user)
  local lines = {} ---@type string[]
  for _, stat in ipairs({
    { locale.gettext("Bash"), before.bash, after.bash, 1 },
    { locale.gettext("Cut"), before.cut, after.cut, 1 },
    { locale.gettext("Ballistic"), before.bullet, after.bullet, 1 },
    { locale.gettext("Acid"), before.acid, after.acid, 1 },
    { locale.gettext("Fire"), before.fire, after.fire, 1 },
    { locale.gettext("Warmth"), before.warmth, after.warmth, 1 },
    { locale.gettext("Encumbrance"), before.encumbrance, after.encumbrance, -1 },
  }) do
    local label, old, new, better = table.unpack(stat)
    table.insert(lines, compare({ label = label, before = tostring(old), after = tostring(new), change = (new - old) * better }))
  end
  local volume = function(amount) return gapi.format_volume(amount) .. " " .. gapi.volume_units_abbr() end
  table.insert(lines, compare({
    label = locale.gettext("Storage"),
    before = volume(before.storage),
    after = volume(after.storage),
    change = after.storage:to_milliliter() - before.storage:to_milliliter(),
  }))
  return table.concat(lines)
end

---Lets the character choose what to change. Nil if they cancel.
---@param job SewingJob
---@return ClothingMod?
function Character:choose_clothing_mod(job)
  local mods = {} ---@type ClothingMod[]
  local actions = {} ---@type { text: string, enable: boolean, desc: string }[]
  for _, id in ipairs(job.options.clothing_mods) do
    local mod = find_mod(id)
    if mod then
      local changed = job.cloth:copy()
      changed:set_clothing_mod(mod.flag, not changed:has_own_flag(mod.flag))
      local obstacle = self:sewing_obstacle({ mod = mod, job = job, result = changed })
      local text = obstacle or locale.gettext(mod.destroy_prompt)
      if not obstacle and not job.cloth:has_own_flag(mod.flag) then
        --~ %1$s: modification desc, %2$d: number of items needed, %3$s: items needed, %4$s: number of charges needed
        text = fill(
          locale.gettext("%1$s (%2$d %3$s and %4$d charges)"),
          locale.lower_first(locale.gettext(mod.implement_prompt)),
          job.items_needed,
          material_for(mod, job):obj():get_name(job.items_needed),
          job.charges_needed
        )
      end
      table.insert(mods, mod)
      table.insert(actions, {
        text = text,
        enable = not obstacle,
        desc = compare_clothes({ before = job.cloth, after = changed, user = self }),
      })
    end
  end
  local choice = menus.pick_described({
    text = locale.gettext("How do you want to modify it?"),
    text_width = 80,
    entries = actions,
  })
  return choice and mods[choice]
end

---Puts a mod on, more or less well. Returns the charges that it takes.
---@param mod ClothingMod
---@param job SewingJob
---@return integer
function Character:sew_clothing_mod(mod, job)
  local cloth, skill = job.cloth, SkillId.new(job.options.skill)
  local material = material_for(mod, job)
  local mods_before = cloth:count_clothing_mods()
  -- TODO: this may take up to 2 minutes, and so should start an activity instead
  self:mod_moves(-math.floor(30 * self:fine_detail_vision_mod()) * 100)
  self:practice(skill, job.items_needed * 3 + 3, 99, false)
  local roll = dice({ count = 3, sides = 2 + self:get_skill_level(skill) })
    + gapi.rng(0, self.dex_cur // 2)
    + gapi.rng(0, self.per_cur // 2)
    - mods_before * 10

  if roll <= 8 then
    local before = cloth:durability_indicator(true)
    local destroyed = cloth:mod_damage(damage_level)
    local text = locale.gettext("You damage your %s trying to modify it!  ( %s-> %s)")
    local after = cloth:durability_indicator(true)
    self:tell({ kind = MsgType.bad, text = fill(text, cloth:tname(1, false, 0), before, after) })
    if destroyed then
      self:tell({ kind = MsgType.bad, text = locale.gettext("You destroy it!") })
      -- Clothes that lie on the ground stay there, as they did in C++.
      if gapi.is_carrying(self, cloth) then self:remove_item_keep_contents(cloth) end
    end
    return job.charges_needed // 2
  elseif roll <= 10 then
    local text = locale.gettext("You fail to modify the clothing, and you waste charges and materials.")
    self:tell({ kind = MsgType.bad, text = text })
    self:consume_component(material, job.items_needed)
    return job.charges_needed
  end

  local well = roll > 14
  local text = well and locale.gettext("You modify your %s!")
    or locale.gettext("You modify your %s, but waste a lot of charges.")
  self:tell({ kind = well and MsgType.good or MsgType.mixed, text = fill(text, cloth:full_name()) })
  self:consume_component(material, job.items_needed)
  cloth:set_clothing_mod(mod.flag, true)
  return well and job.charges_needed // 2 or job.charges_needed
end

---@type IuseFunctionTable
uses.sew_advanced = {
  read = function(given)
    local skill = options_lib.required_text(given, "skill")
    if not SkillId.new(skill):is_valid() then error("Invalid skill", 0) end
    ---@type SewOptions
    return {
      materials = options_lib.optional_table(given, "materials"),
      clothing_mods = options_lib.optional_table(given, "clothing_mods"),
      skill = skill,
    }
  end,
  check = function(params)
    for _, id in ipairs(params.options.clothing_mods) do
      if not find_mod(id) then return ("no clothing mod `%s`"):format(id) end
    end
  end,
  use = function(params)
    ---@type SewOptions
    local options = params.options
    local user, tool = params.user, params.item
    if user:is_npc() or user:is_kept_by_riding() then return 0 end
    if user:is_underwater() then
      user:tell({ kind = MsgType.info, text = locale.gettext("You can't do that while underwater.") })
      return 0
    end
    if not user:can_see_fine_details() then
      gapi.add_msg(MsgType.info, locale.gettext("You can't see to sew!"))
      return 0
    end

    local clothes = {} ---@type Item[]
    for _, item in ipairs(user:items_in_reach(1)) do
      if item:is_armor() and not item:is_firearm() and item:is_made_of_named(options.materials) then
        table.insert(clothes, item)
      end
    end
    local cloth = gapi.choose_item({ title = locale.gettext("Enhance which clothing?"), items = clothes, radius = 1 })
    if not cloth then
      user:tell({ kind = MsgType.info, text = locale.gettext("You do not have that item!") })
      return 0
    end
    if cloth == tool then
      local text = locale.gettext("This can be used to repair or modify other items, not itself.")
      user:tell({ kind = MsgType.info, text = text })
      return 0
    end

    local volume = cloth:volume():to_milliliter()
    ---@type SewingJob
    local job = {
      cloth = cloth,
      tool = tool,
      options = options,
      items_needed = volume // 750 + 1,
      charges_needed = volume // 125 + 10,
    }
    local mod = user:choose_clothing_mod(job)
    if not mod then return 0 end
    if cloth:has_own_flag(mod.flag) then
      local sure = gapi.query_yn(locale.gettext("Are you sure?  You will not gain any materials back."))
      cloth:set_clothing_mod(mod.flag, not sure)
      return 0
    end
    return user:sew_clothing_mod(mod, job)
  end,
}

return uses
