-- Uses of what is eaten, injected or put on the body and takes options from JSON, by the id that items
-- name in `use_action`.

require("lua/lib/methods")
local helpers = require("lua/iuse/helpers")
local options_lib = require("lua/iuse/read_options")
local one_in = helpers.one_in

local category_any = MutationCategoryTraitId.new("ANY")
local effect_accumulated_mutagen = EffectTypeId.new("accumulated_mutagen")
local effect_downed = EffectTypeId.new("downed")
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

return uses
