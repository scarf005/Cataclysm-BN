-- Uses of what is eaten, injected or put on the body and takes options from JSON, by the id that items
-- name in `use_action`.

require("lua/lib/methods")
local helpers = require("lua/iuse/helpers")
local options_lib = require("lua/iuse/read_options")
local one_in = helpers.one_in

local bionic_syringe = BionicDataId.new("bio_syringe")
local category_any = MutationCategoryTraitId.new("ANY")
local effect_accumulated_mutagen = EffectTypeId.new("accumulated_mutagen")
local effect_cig = EffectTypeId.new("cig")
local effect_downed = EffectTypeId.new("downed")
local effect_masked_scent = EffectTypeId.new("masked_scent")
local flag_litcig = JsonFlagId.new("LITCIG")
local morale_mutagen = MoraleTypeDataId.new("morale_mutagen")
local trait_mut_junkie = MutationBranchId.new("MUT_JUNKIE")
local trait_nopain = MutationBranchId.new("NOPAIN")

-- What an injected mutagen of these categories is enjoyed as.
local serum_morale = {
  CHIMERA = MoraleTypeDataId.new("morale_mutagen_chimera"),
  ELFA = MoraleTypeDataId.new("morale_mutagen_elf"),
}
local serum_morale_other = MoraleTypeDataId.new("morale_mutagen_mutation")

local uses = {}

---@param effects EffectOption[]
function Character:take_effects(effects)
  for _, effect in ipairs(effects) do
    self:add_effect(effect.type, effect.duration, effect.part)
    if effect.permanent then self:get_effect(effect.type, effect.part):set_permanent() end
  end
end

---Enjoys a mutagen for an hour, less and less after half of it.
---@param opts { type: MoraleTypeDataId, bonus: integer, max: integer }
function Character:enjoy_mutagen(opts)
  local lasts, fades_after = TimeDuration.from_hours(1), TimeDuration.from_minutes(30)
  self:add_morale(opts.type, opts.bonus, opts.max, lasts, fades_after, false, nil)
end

---Mutates towards a category. Each mutation hurts by a random multiple of `pain`.
---@param opts { category: MutationCategoryTraitId, count: integer, pain: integer }
function Character:mutate_painfully(opts)
  for _ = 1, opts.count do
    self:mutate_category(opts.category)
    self:mod_pain(opts.pain * gapi.rng(1, 5))
  end
end

---@class MutagenOptions
---@field mutation_category MutationCategoryTraitId
---@field is_weak boolean Without balanced mutations, it fails two times out of three.
---@field is_strong boolean It may mutate twice.

---@type IuseFunctionTable
uses.mutagen = {
  read = function(given)
    local options = options_lib.with_defaults(given, { mutation_category = "ANY", is_weak = false, is_strong = false })
    options.mutation_category = MutationCategoryTraitId.new(options.mutation_category)
    return options
  end,
  use = function(params)
    ---@type MutagenOptions
    local options = params.options
    local user = params.user
    local rejected = user:take_mutagen(params.item, "consumed_mutagen")
    if rejected then return rejected end

    local balanced = gapi.get_option_bool("BALANCED_MUTATIONS")
    local any = options.mutation_category == category_any
    if
      balanced
      and any
      and options.is_weak
      and not options.is_strong
      and user:get_effect_int(effect_accumulated_mutagen) < 2
    then
      local question = locale.gettext(
        "Looking at it just makes you tired.  It probably won't work.  Do you want to try anyway?"
      )
      -- NPCs do not agree to such questions.
      if user:is_npc() or not gapi.query_yn(question) then return 0 end
    end
    local used = params.item:charges_per_use()
    if not balanced and options.is_weak and not one_in(3) then return used end
    if balanced and any then
      for _ = 1, (options.is_strong and 1 or 0) + (options.is_weak and 0 or 1) do
        user:add_effect(effect_accumulated_mutagen, TimeDuration.from_days(2))
      end
    end

    if user:has_trait(trait_mut_junkie) then
      user:tell({ kind = MsgType.good, text = locale.gettext("You quiver with anticipation…") })
      user:enjoy_mutagen({ type = morale_mutagen, bonus = 5, max = 50 })
    end
    local category = options.mutation_category:obj()
    user:tell({ text = category:mutagen_message() })
    if one_in(6) then
      user:add_msg_player_or_npc(
        MsgType.bad,
        locale.gettext("You suddenly feel dizzy, and collapse to the ground."),
        locale.gettext("<npcname> suddenly collapses to the ground!")
      )
      user:add_effect(effect_downed, TimeDuration.from_turns(20))
    end

    local count = (options.is_strong and one_in(3)) and 2 or 1
    user:mutate_painfully({ category = options.mutation_category, count = count, pain = category.mutagen_pain })
    user:mod_hunger_units(category.mutagen_hunger * count)
    user:mod_thirst(category.mutagen_thirst * count)
    user:mod_fatigue(category.mutagen_fatigue * count)
    return used
  end,
}

---Screams, louder with more strength.
---@param category MutationCategoryTraitRaw
function Character:scream_from_serum(category)
  self:mod_pain(category.iv_pain)
  gapi.sound({
    pos = self:get_pos_ms(),
    volume = ("%d dB"):format(category.iv_noise + self.str_cur),
    category = "alert",
    text = category:iv_sound_message(),
    id = category:iv_sound_id(),
    variant = category:iv_sound_variant(),
  })
end

---@class MutagenIvOptions
---@field mutation_category MutationCategoryTraitId
---@field tier integer The highest threshold that it can cross.

---@type IuseFunctionTable
uses.mutagen_iv = {
  read = function(given)
    local options = options_lib.with_defaults(given, { mutation_category = "ANY", tier = 1 })
    options.mutation_category = MutationCategoryTraitId.new(options.mutation_category)
    return options
  end,
  use = function(params)
    ---@type MutagenIvOptions
    local options = params.options
    local user = params.user
    local rejected = user:take_mutagen(params.item, "injected_mutagen")
    if rejected then return rejected end

    local category = options.mutation_category:obj()
    local is_junkie = user:has_trait(trait_mut_junkie)
    user:tell({ text = is_junkie and category:junkie_message() or category:iv_message() })

    -- The first try lets this very dose give mutations from behind the threshold.
    local threshold = { category = options.mutation_category, tier = options.tier }
    user:cross_threshold(threshold)
    if user:is_avatar() and category.iv_sound and not user:has_trait(trait_nopain) then
      user:scream_from_serum(category)
    end

    local count = category.iv_min_mutations
    for _ = 1, category.iv_additional_mutations do
      if not one_in(category.iv_additional_mutations_chance) then count = count + 1 end
    end
    user:mutate_painfully({ category = options.mutation_category, count = count, pain = category.iv_pain })
    user:mod_stored_kcal(-10 * category.iv_hunger * count)
    user:mod_thirst(category.iv_thirst * count)
    user:mod_fatigue(category.iv_fatigue * count)

    local own_morale = serum_morale[options.mutation_category:str()]
    if own_morale or category.iv_morale > 0 then
      user:enjoy_mutagen({
        type = own_morale or serum_morale_other,
        bonus = category.iv_morale,
        max = category.iv_morale_max,
      })
    end
    if category.iv_sleep and not one_in(3) then
      user:tell({ kind = MsgType.bad, text = category:iv_sleep_message() })
      -- Intelligence shortens the sleep.
      user:fall_asleep(TimeDuration.from_turns(category.iv_sleep_dur - 5 * user.int_cur))
    end

    -- The new mutations may be what was missing.
    user:cross_threshold(threshold)
    return params.item:charges_per_use()
  end,
}

---@class ChangeScentOptions
---@field scent_typeid ScentTypeId
---@field moves integer
---@field charges_to_use integer
---@field scent_mod integer How strongly it masks the smell.
---@field duration TimeDuration
---@field waterproof boolean
---@field effects EffectOption[]

---@type IuseFunctionTable
uses.change_scent = {
  read = function(given)
    local options = options_lib.with_defaults(given, {
      moves = 100,
      charges_to_use = 1,
      scent_mod = 0,
      duration = "0 turns",
      waterproof = false,
    })
    options.duration = TimeDuration.parse(options.duration)
    options.scent_typeid = ScentTypeId.new(options_lib.required_text(given, "scent_typeid"))
    options.effects = options_lib.effects(given)
    return options
  end,
  check = function(params)
    ---@type ChangeScentOptions
    local options = params.options
    if not options.scent_typeid:is_valid() then return "Invalid scent type id." end
    return options_lib.check_effects(options.effects)
  end,
  use = function(params)
    ---@type ChangeScentOptions
    local options = params.options
    local user = params.user
    -- The engine restores this smell when the mask is gone.
    user:set_value("prev_scent", user:get_scent():str())
    if options.waterproof then user:set_value("waterproof_scent", "true") end
    user:add_effect(effect_masked_scent, options.duration, nil, options.scent_mod)
    user:set_scent(options.scent_typeid)
    user:mod_moves(-options.moves)
    local text = locale.gettext("You use the %s to mask your scent")
    gapi.add_msg(MsgType.info, helpers.fill(text, params.item:full_name()))
    user:take_effects(options.effects)
    return options.charges_to_use
  end,
}

---@class VitaminDose
---@field id VitaminId
---@field low integer
---@field high integer

---@class EffectAddiction
---@field effect string
---@field addiction string What having too much of the effect makes addicted to.

---@class ConsumeDrugOptions
---@field activation_message string `%s` in it is the name of the drug.
---@field charges_needed NamedAmount[] What it uses up, such as fire. With -1, it only has to be there.
---@field tools_needed NamedAmount[] What has to be there.
---@field effects EffectOption[]
---@field stat_adjustments NamedAmount[]
---@field fields_produced NamedAmount[] The intensity of each field that it leaves around.
---@field moves integer
---@field fake_item string An item whose effects on the body come on top.
---@field lit_item string What burns while it is smoked.
---@field smoking_duration integer For how many minutes that burns.
---@field too_much_threshold number Minutes of an effect that are too much, for each level of addiction.
---@field addiction_type_too_much EffectAddiction[]
---@field snippet_category string A text of this category is shown now and then.
---@field snippet_chance integer It is shown one time out of this many.
---@field do_weed_msg boolean Shows a thought of someone high instead.
---@field vitamins VitaminDose[]
---@field used_up_item string What is left.

---@param given table
---@return VitaminDose[]
local read_vitamins = function(given)
  local vitamins = {} ---@type VitaminDose[]
  for _, dose in ipairs(options_lib.optional_table(given, "vitamins")) do
    local id, low, high = dose[1], dose[2], dose[3] or dose[2]
    if type(id) ~= "string" or type(low) ~= "number" or type(high) ~= "number" then
      error("each of `vitamins` must be a vitamin and one or two numbers", 0)
    end
    table.insert(vitamins, { id = VitaminId.new(id), low = low, high = high })
  end
  return vitamins
end

---@param given table
---@return EffectAddiction[]
local read_addictions = function(given)
  local addictions = {} ---@type EffectAddiction[]
  for _, pair in ipairs(options_lib.optional_table(given, "addiction_type_too_much")) do
    if type(pair[1]) ~= "string" or type(pair[2]) ~= "string" then
      error("each of `addiction_type_too_much` must be an effect and an addiction", 0)
    end
    table.insert(addictions, { effect = pair[1], addiction = pair[2] })
  end
  return addictions
end

---Joins names as in "a, b, and c".
---@param names string[]
---@return string
local enumerate = function(names)
  local text = names[1] or ""
  for index = 2, #names do
    local separator = locale.gettext(", ")
    if index == #names then
      separator = #names > 2 and locale.gettext(", and ") or locale.gettext(" and ")
    end
    text = text .. separator .. names[index]
  end
  return text
end

---What a drug needs and the character lacks. A character with the bionic syringe needs no other.
---@param options ConsumeDrugOptions
---@return ItypeId?
function Character:missing_for_drug(options)
  for _, tool in ipairs(options.tools_needed) do
    local type = ItypeId.new(tool.id)
    local built_in = tool.id == "syringe" and self:has_bionic(bionic_syringe)
    if not built_in and not self:has_amount(type, 1) then return type end
  end
  for _, need in ipairs(options.charges_needed) do
    local type = ItypeId.new(need.id)
    if not self:has_charges(type, need.amount == -1 and 1 or need.amount) then return type end
  end
end

---Whether the character has had more of an effect than the addiction to it excuses. Only smoking counts.
---@param options ConsumeDrugOptions
function Character:feel_overdose(options)
  for _, link in ipairs(options.addiction_type_too_much) do
    local addiction = link.addiction
    if link.effect == "cig" then
      local seconds = math.floor(60 * options.too_much_threshold) * (self:addiction_level(addiction) + 1)
      if self:get_effect_dur(effect_cig) > TimeDuration.from_seconds(seconds) then
        local text = locale.gettext("Ugh, too much %s… you feel nasty.")
        self:tell({ kind = MsgType.bad, text = helpers.fill(text, addiction) })
        return
      end
    end
  end
end

---@type IuseFunctionTable
uses.consume_drug = {
  read = function(given)
    local options = options_lib.with_defaults(given, {
      activation_message = "",
      moves = 100,
      fake_item = "",
      lit_item = "",
      smoking_duration = 0,
      too_much_threshold = 10,
      snippet_category = "",
      snippet_chance = 5,
      do_weed_msg = false,
      used_up_item = "",
      -- Nothing uses these three, but items may have them.
      tolerance_mod = 1.2,
      lightweight_mod = 0.8,
      tolerance_lightweight_effected = true,
    })
    for _, name in ipairs({ "charges_needed", "tools_needed", "stat_adjustments", "fields_produced" }) do
      options[name] = options_lib.amounts(given, name)
    end
    options.effects = options_lib.effects(given)
    options.addiction_type_too_much = read_addictions(given)
    options.vitamins = read_vitamins(given)
    return options
  end,
  check = function(params)
    ---@type ConsumeDrugOptions
    local options = params.options
    for _, link in ipairs(options.addiction_type_too_much) do
      if not AddictionTypeDataId.new(link.addiction):is_valid() then
        return ('unknown addiction type "%s" in addiction_type_too_much'):format(link.addiction)
      end
    end
    return options_lib.check_effects(options.effects)
  end,
  info = function(params)
    ---@type ConsumeDrugOptions
    local options = params.options
    local lines = {} ---@type ItemInfoLine[]
    local vitamins = {}
    for _, dose in ipairs(options.vitamins) do
      local day_share = gapi.get_avatar():vitamin_rate(dose.id):to_seconds() / 86400
      if day_share > 0 then
        local low, high = math.floor(dose.low * day_share * 100), math.floor(dose.high * day_share * 100)
        local percent = low == high and tostring(low) or ("%d-%d"):format(low, high)
        table.insert(vitamins, ("%s (%s%%)"):format(dose.id:obj():name(), percent))
      end
    end
    if #vitamins > 0 then
      table.insert(lines, { category = "TOOL", text = locale.gettext("Vitamins (RDA): "), format = enumerate(vitamins) })
    end
    for _, tool in ipairs(options.tools_needed) do
      if tool.id == "syringe" then
        local text = locale.gettext("You need a <info>syringe</info> to inject this drug.")
        table.insert(lines, { category = "TOOL", text = text })
      end
    end
    return lines
  end,
  use = function(params)
    ---@type ConsumeDrugOptions
    local options = params.options
    local user = params.user
    local name = params.item:type_name(1)

    local missing = user:missing_for_drug(options)
    if missing then
      local needed = missing:obj():get_name(1)
      user:tell({ text = helpers.fill(locale.gettext("You need %1$s to consume %2$s!"), needed, name) })
      local npc = user:as_npc()
      if npc then npc:say(helpers.fill(locale.gettext("I need a %1$s to consume %2$s!"), needed, name)) end
      return 0
    end
    if options.lit_item ~= "" then
      local lit = user:items_with(function(it) return it:is_active() and it:has_flag(flag_litcig) end)[1]
      if lit then
        local text = locale.gettext("You're already smoking a %s!")
        user:tell({ kind = MsgType.info, text = helpers.fill(text, lit:full_name()) })
        return 0
      end
    end

    if options.activation_message ~= "" then
      user:tell({ text = helpers.fill(locale.gettext(options.activation_message), name) })
    end
    if options.smoking_duration ~= 0 then
      local cig = gapi.create_item(ItypeId.new(options.lit_item), -1)
      cig:activate()
      cig:set_counter(60 * options.smoking_duration)
      user:add_item(cig)
    end
    if options.do_weed_msg and one_in(options.snippet_chance) then user:share_high_thought() end
    if options.fake_item ~= "" then user:apply_effects_of(ItypeId.new(options.fake_item)) end

    for _, effect in ipairs(options.effects) do
      if effect.type == effect_cig then user:feel_overdose(options) end
      user:take_effects({ effect })
    end
    for _, stat in ipairs(options.stat_adjustments) do
      user:mod_stat(stat.id, stat.amount)
    end
    local map, center = gapi.get_map(), user:get_pos_ms()
    for _, field in ipairs(options.fields_produced) do
      for _ = 1, 3 do
        local pos = center + TripointRelMs.new(gapi.rng(-2, 2), gapi.rng(-2, 2), 0)
        map:add_field_at(pos, FieldTypeId.new(field.id):int_id(), field.amount, TimeDuration.from_turns(0))
      end
    end
    for _, dose in ipairs(options.vitamins) do
      -- A body that needs none of a vitamin does not store it either.
      local needs_none = user:vitamin_rate(dose.id):to_seconds() <= 0
      user:vitamin_mod(dose.id, gapi.rng(dose.low, dose.high), needs_none)
    end
    if options.snippet_category ~= "" and one_in(options.snippet_chance) then
      user:tell({ text = snippets.random(options.snippet_category) })
    end

    for _, need in ipairs(options.charges_needed) do
      if need.amount ~= -1 then user:use_charges(ItypeId.new(need.id), need.amount) end
    end
    if options.used_up_item ~= "" then
      local left = gapi.create_item(ItypeId.new(options.used_up_item), -1)
      left:set_age(params.item:age())
      user:i_add_or_drop(left)
    end
    user:mod_moves(-options.moves)
    return params.item:charges_per_use()
  end,
}

return uses
