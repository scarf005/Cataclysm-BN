-- Item uses, by the id that items name in `use_action`.

local helpers = require("lua/iuse/helpers")
local charges_to_use, name_of, one_in, tell = helpers.charges_to_use, helpers.name_of, helpers.one_in, helpers.tell

local activity_meditate = ActivityTypeId.new("ACT_MEDITATE")
local activity_mind_splicer = ActivityTypeId.new("ACT_MIND_SPLICER")
local body_torso = BodyPartTypeId.new("torso")
local effect_adrenaline = EffectTypeId.new("adrenaline")
local effect_antibiotic = EffectTypeId.new("antibiotic")
local effect_asthma = EffectTypeId.new("asthma")
local effect_bloodworms = EffectTypeId.new("bloodworms")
local effect_boomered = EffectTypeId.new("boomered")
local effect_brainworms = EffectTypeId.new("brainworms")
local effect_contacts = EffectTypeId.new("contacts")
local effect_datura = EffectTypeId.new("datura")
local effect_dermatik = EffectTypeId.new("dermatik")
local effect_docile = EffectTypeId.new("docile")
local effect_drunk = EffectTypeId.new("drunk")
local effect_foodpoison = EffectTypeId.new("foodpoison")
local effect_formication = EffectTypeId.new("formication")
local effect_fungus = EffectTypeId.new("fungus")
local effect_hallu = EffectTypeId.new("hallu")
local effect_infected = EffectTypeId.new("infected")
local effect_jetinjector = EffectTypeId.new("jetinjector")
local effect_paincysts = EffectTypeId.new("paincysts")
local effect_poison = EffectTypeId.new("poison")
local effect_shakes = EffectTypeId.new("shakes")
local effect_smoke = EffectTypeId.new("smoke")
local effect_spores = EffectTypeId.new("spores")
local effect_stimpack = EffectTypeId.new("stimpack")
local effect_tapeworm = EffectTypeId.new("tapeworm")
local effect_teargas = EffectTypeId.new("teargas")
local effect_took_antiasthmatic = EffectTypeId.new("took_antiasthmatic")
local effect_took_flumed = EffectTypeId.new("took_flumed")
local effect_took_prozac = EffectTypeId.new("took_prozac")
local effect_took_prozac_bad = EffectTypeId.new("took_prozac_bad")
local effect_took_thorazine = EffectTypeId.new("took_thorazine")
local effect_took_xanax = EffectTypeId.new("took_xanax")
local effect_valium = EffectTypeId.new("valium")
local effect_visuals = EffectTypeId.new("visuals")
local flag_acid = JsonFlagId.new("ACID")
local flag_bled = JsonFlagId.new("BLED")
local flag_hidden_poison = JsonFlagId.new("HIDDEN_POISON")
local item_acid = ItypeId.new("acid")
local item_blood = ItypeId.new("blood")
local item_data_card = ItypeId.new("data_card")
local item_splicer_corpse = ItypeId.new("rmi2_corpse")
local item_wax = ItypeId.new("wax")
local mon_spore = MonsterTypeId.new("mon_spore")
local morale_food_bad = MoraleTypeDataId.new("morale_food_bad")
local morale_food_good = MoraleTypeDataId.new("morale_food_good")
local skill_firstaid = SkillId.new("firstaid")
local species_fungus = SpeciesTypeId.new("FUNGUS")
local species_zombie = SpeciesTypeId.new("ZOMBIE")
local trait_acidblood = MutationBranchId.new("ACIDBLOOD")
local trait_acidproof = MutationBranchId.new("ACIDPROOF")
local trait_alcmet = MutationBranchId.new("ALCMET")
local trait_eatdead = MutationBranchId.new("EATDEAD")
local trait_hyperopic = MutationBranchId.new("HYPEROPIC")
local trait_lightweight = MutationBranchId.new("LIGHTWEIGHT")
local trait_myopic = MutationBranchId.new("MYOPIC")
local trait_nopain = MutationBranchId.new("NOPAIN")
local trait_poisresist = MutationBranchId.new("POISRESIST")
local trait_spiritual = MutationBranchId.new("SPIRITUAL")
local trait_tolerance = MutationBranchId.new("TOLERANCE")
local trait_ursine_eye = MutationBranchId.new("URSINE_EYE")

local moves_per_second = 100

---Refuses the use underwater.
---@param use fun(params: ItemUseParams): integer
---@return fun(params: ItemUseParams): integer
local dry = function(use)
  return function(params)
    if params.user:is_underwater() then
      tell(params.user, { kind = MsgType.info, text = locale.gettext("You can't do that while underwater.") })
      return 0
    end
    return use(params)
  end
end

local items = {}

---@param params ItemUseParams
items.ANTICONVULSANT = function(params)
  local user = params.user
  tell(user, { text = locale.gettext("You take some anticonvulsant medication.") })
  -- Strength reduces the duration.
  local seconds = 8 * 3600 - user.str_cur * gapi.rng(0, 10 * 60)
  if user:has_trait(trait_tolerance) then seconds = seconds - 3600 end
  if user:has_trait(trait_lightweight) then seconds = seconds + 2 * 3600 end
  user:add_effect(effect_valium, TimeDuration.from_seconds(seconds))
  if user:has_effect(effect_shakes) then
    user:remove_effect(effect_shakes)
    tell(user, { kind = MsgType.good, text = locale.gettext("You stop shaking.") })
  end
  return charges_to_use(params.item)
end

---@param params ItemUseParams
items.POISON = function(params)
  local user = params.user
  if user:has_trait(trait_eatdead) then return charges_to_use(params.item) end
  -- NPCs have a magical sense of what is inedible.
  if
    not params.item:has_flag(flag_hidden_poison)
    and (
      user:is_npc() or not gapi.query_yn(locale.gettext("Are you sure you want to eat this?  It looks poisonous…"))
    )
  then
    return 0
  end
  if not user:has_trait(trait_poisresist) then user:add_effect(effect_poison, TimeDuration.from_minutes(15)) end
  user:add_effect(effect_foodpoison, TimeDuration.from_hours(3))
  return charges_to_use(params.item)
end

items.CONTACTS = dry(function(params)
  local user = params.user
  local duration = TimeDuration.from_seconds(gapi.rng(6 * 86400, 8 * 86400))
  local put_in = function()
    user:mod_moves(-20 * moves_per_second)
    user:add_effect(effect_contacts, duration)
  end
  if user:has_effect(effect_contacts) then
    if not gapi.query_yn(locale.gettext("Replace your current lenses?")) then
      tell(user, { text = string.format(locale.gettext("You don't do anything with your %s."), name_of(params.item)) })
      return 0
    end
    tell(user, { text = string.format(locale.gettext("You replace your current %s."), name_of(params.item)) })
    user:remove_effect(effect_contacts)
  elseif user:has_trait(trait_hyperopic) or user:has_trait(trait_myopic) or user:has_trait(trait_ursine_eye) then
    tell(user, { text = string.format(locale.gettext("You put the %s in your eyes."), name_of(params.item)) })
  else
    tell(user, { kind = MsgType.info, text = locale.gettext("Your vision is fine already.") })
    return 0
  end
  put_in()
  return charges_to_use(params.item)
end)

items.ANTIPARASITIC = dry(function(params)
  local user = params.user
  tell(user, { text = locale.gettext("You take some antiparasitic medication.") })
  -- In the order they are treated. `hurts` parasites cause pain when they die, except with NOPAIN.
  local parasites = {
    {
      effect = effect_dermatik,
      kind = MsgType.good,
      text = locale.gettext("The itching sensation under your skin fades away."),
    },
    {
      effect = effect_tapeworm,
      kind = MsgType.mixed,
      text = locale.gettext("Your bowels spasm painfully as something inside them dies."),
      nopain_text = locale.gettext("Your bowels clench as something inside them dies."),
      hurts = true,
    },
    {
      effect = effect_bloodworms,
      kind = MsgType.neutral,
      text = locale.gettext("Your skin prickles and your veins itch for a few moments."),
    },
    {
      effect = effect_brainworms,
      kind = MsgType.mixed,
      text = locale.gettext("Your head pounds like a sore tooth as something inside of it dies."),
      nopain_text = locale.gettext("The pressure inside your head feels better already."),
      hurts = true,
    },
    {
      effect = effect_paincysts,
      kind = MsgType.good,
      text = locale.gettext("The pain in your joints goes away."),
      nopain_text = locale.gettext("The stiffness in your joints goes away."),
    },
  }
  for _, parasite in ipairs(parasites) do
    if user:has_effect(parasite.effect) then
      user:remove_effect(parasite.effect)
      if parasite.nopain_text and user:has_trait(trait_nopain) then
        tell(user, { kind = MsgType.good, text = parasite.nopain_text })
      else
        tell(user, { kind = parasite.kind, text = parasite.text })
        if parasite.hurts then user:mod_pain(gapi.rng(8, 24)) end
      end
    end
  end
  return charges_to_use(params.item)
end)

items.ANTIFUNGAL = dry(function(params)
  local user = params.user
  tell(user, { text = locale.gettext("You take some antifungal medication.") })
  if user:has_effect(effect_fungus) then
    user:remove_effect(effect_fungus)
    tell(user, {
      kind = MsgType.warning,
      text = locale.gettext("You feel a burning sensation under your skin that quickly fades away."),
    })
  end
  if user:has_effect(effect_spores) and not user:has_effect(effect_fungus) then
    tell(user, { kind = MsgType.warning, text = locale.gettext("Your skin grows warm for a moment.") })
  end
  return charges_to_use(params.item)
end)

---@param params ItemUseParams
items.ANTIBIOTIC = function(params)
  local user = params.user
  user:add_msg_player_or_npc(
    MsgType.neutral,
    locale.gettext("You take some antibiotics."),
    locale.gettext("<npcname> takes some antibiotics.")
  )
  if user:has_effect(effect_infected) and not user:has_effect(effect_antibiotic) then
    tell(user, {
      kind = MsgType.good,
      text = locale.gettext("Maybe just placebo effect, but you feel a little better as the dose settles in."),
    })
  end
  user:add_effect(effect_antibiotic, TimeDuration.from_hours(12))
  return charges_to_use(params.item)
end

items.EYEDROPS = dry(function(params)
  local user = params.user
  local item = params.item
  if item.charges < charges_to_use(item) then
    tell(user, { text = string.format(locale.gettext("You're out of %s."), name_of(item)) })
    return 0
  end
  tell(user, { text = string.format(locale.gettext("You use your %s."), name_of(item)) })
  user:mod_moves(-10 * moves_per_second)
  if user:has_effect(effect_boomered) then
    user:remove_effect(effect_boomered)
    tell(user, { kind = MsgType.good, text = locale.gettext("You wash the slime from your eyes.") })
  end
  return charges_to_use(item)
end)

---@param params ItemUseParams
items.THORAZINE = function(params)
  local user = params.user
  if user:has_effect(effect_took_thorazine) then
    user:remove_effect(effect_took_thorazine)
    user:mod_fatigue(15)
  end
  user:add_effect(effect_took_thorazine, TimeDuration.from_hours(12))
  user:mod_fatigue(5)
  user:remove_effect(effect_hallu)
  user:remove_effect(effect_visuals)
  if not user:has_effect(effect_dermatik) then user:remove_effect(effect_formication) end
  if gapi.rng(0, 49) == 0 then -- adverse reaction
    tell(user, { kind = MsgType.bad, text = locale.gettext("You feel completely exhausted.") })
    user:mod_fatigue(50)
  else
    tell(user, { kind = MsgType.warning, text = locale.gettext("You feel a bit wobbly.") })
  end
  return charges_to_use(params.item)
end

---@param params ItemUseParams
items.PROZAC = function(params)
  local user = params.user
  if user:has_effect(effect_took_prozac) then
    user:mod_stim(3)
  else
    user:add_effect(effect_took_prozac, TimeDuration.from_hours(12))
  end
  if gapi.rng(0, 15) == 0 then -- adverse reaction, same duration as the prozac effect
    tell(user, { kind = MsgType.warning, text = locale.gettext("You suddenly feel hollow inside.") })
    user:add_effect(effect_took_prozac_bad, user:get_effect_dur(effect_took_prozac))
  end
  return charges_to_use(params.item)
end

---@param params ItemUseParams
items.INHALER = function(params)
  local user = params.user
  user:add_msg_player_or_npc(
    MsgType.neutral,
    locale.gettext("You take a puff from your inhaler."),
    locale.gettext("<npcname> takes a puff from their inhaler.")
  )
  if not user:remove_effect(effect_asthma) then
    user:mod_fatigue(-3) -- without asthma it works as a stimulant
    if gapi.rng(0, 19) == 0 then -- with a small risk of an adverse reaction
      local duration = TimeDuration.make_random(TimeDuration.from_minutes(2), TimeDuration.from_minutes(5))
      user:add_effect(effect_shakes, duration)
    end
  end
  local duration = TimeDuration.make_random(TimeDuration.from_hours(1), TimeDuration.from_hours(2))
  user:add_effect(effect_took_antiasthmatic, duration)
  user:remove_effect(effect_smoke)
  return charges_to_use(params.item)
end

---@param params ItemUseParams
items.OXYGEN_BOTTLE = function(params)
  local user = params.user
  local name = name_of(params.item)
  user:mod_moves(-10 * moves_per_second)
  user:add_msg_player_or_npc(
    MsgType.neutral,
    string.format(locale.gettext("You breathe deeply from the %s"), name),
    string.format(locale.gettext("<npcname> breathes from the %s"), name)
  )
  if user:has_effect(effect_smoke) then
    user:remove_effect(effect_smoke)
  elseif user:has_effect(effect_teargas) then
    user:remove_effect(effect_teargas)
  elseif user:has_effect(effect_asthma) then
    user:remove_effect(effect_asthma)
  elseif user:get_stim() < 16 then
    user:mod_stim(8)
    user:mod_painkiller(2)
  end
  user:mod_painkiller(2)
  return charges_to_use(params.item)
end

---@param params ItemUseParams
items.JET_INJECTOR = function(params)
  local user = params.user
  if not params.item:ammo_sufficient() then
    tell(user, { kind = MsgType.info, text = locale.gettext("The jet injector is empty.") })
    return 0
  end
  tell(user, { text = locale.gettext("You inject yourself with the jet injector.") })
  -- Intensity is 2 here because intensity 1 is the comedown.
  user:add_effect(effect_jetinjector, TimeDuration.from_minutes(20), nil, 2)
  user:mod_painkiller(20)
  user:mod_stim(10)
  user:healall(20)
  if
    user:has_effect(effect_jetinjector) and user:get_effect_dur(effect_jetinjector) > TimeDuration.from_minutes(20)
  then
    tell(user, { kind = MsgType.warning, text = locale.gettext("Your heart is beating alarmingly fast!") })
  end
  return charges_to_use(params.item)
end

---@param params ItemUseParams
items.MEDITATE = function(params)
  local user = params.user
  if user:is_mounted() then
    tell(user, { kind = MsgType.info, text = locale.gettext("You cannot do that while mounted.") })
    return 0
  end
  if user:has_trait(trait_spiritual) then
    user:assign_lua_activity({ type = activity_meditate, duration = TimeDuration.from_minutes(20) })
  else
    local text = locale.gettext("This %s probably meant a lot to someone at one time.")
    tell(user, { text = string.format(text, name_of(params.item)) })
  end
  return charges_to_use(params.item)
end

---@param params ItemUseParams
items.PHEROMONE = function(params)
  local user = params.user
  local pos = params.pos
  if not params.item:ammo_sufficient() then return 0 end
  if user:is_underwater() then
    tell(user, { kind = MsgType.info, text = locale.gettext("You can't do that while underwater.") })
    return 0
  end
  if pos.x == -999 or pos.y == -999 then return 0 end
  user:add_msg_player_or_npc(
    MsgType.neutral,
    locale.gettext("You squeeze the pheromone ball…"),
    locale.gettext("<npcname> squeezes the pheromone ball…")
  )
  user:mod_moves(-15)

  local converts = 0
  for _, p in ipairs(gapi.get_map():points_in_radius(pos, 4)) do
    local critter = gapi.get_monster_at(p, true)
    if
      critter
      and critter:in_species(species_zombie)
      and critter.friendly == 0
      and gapi.rng(0, 500) > critter:get_hp()
    then
      converts = converts + 1
      critter.anger = 0
    end
  end

  local kind, text = MsgType.good, locale.gettext("…and several nearby zombies become passive!")
  if converts == 0 then
    kind, text = MsgType.neutral, locale.gettext("…but nothing happens.")
  elseif converts == 1 then
    text = locale.gettext("…and a nearby zombie becomes passive!")
  end
  -- The avatar reads this for itself, and for an NPC that it sees.
  user:add_msg_player_or_npc(kind, text, text)
  return charges_to_use(params.item)
end

items.DOG_WHISTLE = dry(function(params)
  local user = params.user
  tell(user, { text = locale.gettext("You blow your dog whistle.") })
  -- Only the avatar reads about the dogs, and only about those it sees.
  local seen = user:is_avatar() and gapi.get_monsters_if({ sees = { user } }) or {}
  local sees = function(monster)
    local pos = monster:get_pos_ms()
    -- The filter leaves out a monster on the same tile, such as a mount.
    if pos == user:get_pos_ms() then return true end
    for _, other in ipairs(seen) do
      if other:get_pos_ms() == pos then return true end
    end
    return false
  end
  for _, critter in ipairs(gapi.get_all_monsters()) do
    if
      critter.friendly ~= 0 and (critter:has_flag(MonsterFlag.DOGFOOD) or critter:has_flag(MonsterFlag.DOG_WHISTLE))
    then
      local heard = sees(critter)
      local text
      if critter:has_effect(effect_docile) then
        text = locale.gettext("Your %s looks ready to attack.")
        critter:remove_effect(effect_docile)
      else
        text = locale.gettext("Your %s goes docile.")
        critter:add_effect(effect_docile, TimeDuration.from_turns(1))
      end
      if heard then tell(user, { text = string.format(text, critter:get_name()) }) end
    end
  end
  return charges_to_use(params.item)
end)

---@param params ItemUseParams
items.HONEYCOMB = function(params)
  local map = gapi.get_map()
  for _ = 1, 2 do
    map:create_item_at(params.user:get_pos_ms(), item_wax, -1)
  end
  return charges_to_use(params.item)
end

---@param params ItemUseParams
items.XANAX = function(params)
  local user = params.user
  tell(user, { text = string.format(locale.gettext("You take some %s."), name_of(params.item)) })
  user:add_effect(effect_took_xanax, TimeDuration.from_minutes(90))
  return charges_to_use(params.item)
end

---@class AlcoholStrength
---@field lasts integer @How long the drink lasts, in seconds.
---@field per_strength integer @What each point of strength takes off, in seconds.
---@field metabolized integer @`lasts` for a character who digests alcohol.
---@field metabolized_per_strength integer
---@field tolerance integer @What tolerance takes off, and what a light weight adds.

---@param strength AlcoholStrength
---@return fun(params: ItemUseParams): integer
local alcohol = function(strength)
  ---@param params ItemUseParams
  return function(params)
    local user = params.user
    local seconds = strength.lasts - strength.per_strength * user.str_max
    if user:has_trait(trait_alcmet) then
      seconds = strength.metabolized - strength.metabolized_per_strength * user.str_max
      -- The drink feeds, and does not depress.
      local comestible = params.item:get_type():obj():slot_comestible()
      local stimulant = comestible and math.abs(comestible.stimulant_type) or 0
      user:mod_stored_kcal(10 * stimulant)
      user:mod_stim(stimulant)
    elseif user:has_trait(trait_tolerance) then
      seconds = seconds - strength.tolerance
    elseif user:has_trait(trait_lightweight) then
      seconds = seconds + strength.tolerance
    end
    user:add_effect(effect_drunk, TimeDuration.from_seconds(seconds))
    return charges_to_use(params.item)
  end
end

items.ALCOHOL_WEAK = alcohol({
  lasts = 22 * 60,
  per_strength = 36,
  metabolized = 6 * 60,
  metabolized_per_strength = 36,
  tolerance = 9 * 60,
})
items.ALCOHOL = alcohol({
  lasts = 34 * 60,
  per_strength = 60,
  metabolized = 14 * 60,
  metabolized_per_strength = 60,
  tolerance = 16 * 60,
})
items.ALCOHOL_STRONG = alcohol({
  lasts = 45 * 60,
  per_strength = 72,
  metabolized = 18 * 60,
  metabolized_per_strength = 60,
  tolerance = 24 * 60,
})

---Lets spores burst out of the character, into creatures and free tiles around.
---@param user Character
local release_spores = function(user)
  local map = gapi.get_map()
  local center = user:get_pos_ms()
  local left = gapi.rng(1, 6)
  for _, pos in ipairs(map:points_in_radius(center, 1)) do
    if left == 0 then return end
    if
      pos ~= center
      and map:is_passable(pos)
      and not map:is_obstructed_by_vehicle(center, pos)
      and gapi.x_in_y(left, 8)
    then
      local critter = gapi.get_monster_at(pos)
      if critter then
        if gapi.get_avatar():sees(pos) and not critter:in_species(species_fungus) then
          local text = locale.gettext("The %s is covered in tiny spores!")
          gapi.add_msg(MsgType.warning, string.format(text, critter:get_name()))
        end
        if not critter:make_fungus() then critter:die(user) end
      else
        gapi.place_critter_around(mon_spore, pos, 0)
      end
      left = left - 1
    end
  end
end

---@param params ItemUseParams
items.FUNGICIDE = dry(function(params)
  local user = params.user
  local has_fungus = user:has_effect(effect_fungus)
  local has_spores = user:has_effect(effect_spores)
  if user:is_npc() and not has_fungus and not has_spores then return 0 end
  user:add_msg_player_or_npc(
    MsgType.neutral,
    locale.gettext("You use your fungicide."),
    locale.gettext("<npcname> uses some fungicide")
  )
  if has_fungus and one_in(3) then
    user:remove_effect(effect_fungus)
    tell(user, {
      kind = MsgType.warning,
      text = locale.gettext("You feel a burning sensation under your skin that quickly fades away."),
    })
  end
  if has_spores and one_in(2) then
    if not user:has_effect(effect_fungus) then
      tell(user, { kind = MsgType.warning, text = locale.gettext("Your skin grows warm for a moment.") })
    end
    user:remove_effect(effect_spores)
    release_spores(user)
  end
  return charges_to_use(params.item)
end)

---@param params ItemUseParams
items.VACCINE = function(params)
  local user = params.user
  tell(user, { text = locale.gettext("You inject the vaccine.") })
  tell(user, { kind = MsgType.good, text = locale.gettext("You feel tough.") })
  user:mod_healthy_mod(200, 200)
  user:mod_pain(3)
  helpers.keep_syringe(user, params.item)
  return charges_to_use(params.item)
end

---@param params ItemUseParams
items.ANTIASTHMATIC = function(params)
  local user = params.user
  tell(user, {
    kind = MsgType.good,
    text = locale.gettext("You no longer need to worry about asthma attacks, at least for a while."),
  })
  user:add_effect(effect_took_antiasthmatic, TimeDuration.from_days(1))
  return charges_to_use(params.item)
end

---@param params ItemUseParams
items.SLEEP = function(params)
  tell(params.user, { kind = MsgType.warning, text = locale.gettext("You feel sleepy…") })
  return charges_to_use(params.item)
end

---@param params ItemUseParams
items.DATURA = function(params)
  local user = params.user
  if user:is_npc() then return 0 end
  user:add_effect(effect_datura, TimeDuration.make_random(TimeDuration.from_hours(3), TimeDuration.from_hours(13)))
  tell(user, { text = locale.gettext("You eat the datura seed.") })
  if user:has_trait(trait_spiritual) then
    local lasts, fades_after = TimeDuration.from_hours(2), TimeDuration.from_hours(1)
    user:add_morale(morale_food_good, 36, 72, lasts, fades_after, false, params.item:get_type():obj())
  end
  return charges_to_use(params.item)
end

---@param params ItemUseParams
items.FLUMED = function(params)
  local user = params.user
  user:add_effect(effect_took_flumed, TimeDuration.from_hours(10))
  tell(user, { text = string.format(locale.gettext("You take some %s"), name_of(params.item)) })
  return charges_to_use(params.item)
end

---@param params ItemUseParams
items.FLUSLEEP = function(params)
  local user = params.user
  user:add_effect(effect_took_flumed, TimeDuration.from_hours(12))
  tell(user, { text = string.format(locale.gettext("You take some %s"), name_of(params.item)) })
  tell(user, { kind = MsgType.warning, text = locale.gettext("You feel sleepy…") })
  return charges_to_use(params.item)
end

---@param item Item
---@return boolean
local is_drink = function(item) return item:get_type():obj().phase == Phase.liquid end

---@param params ItemUseParams
items.BLECH = function(params)
  local user = params.user
  local item = params.item
  local question = is_drink(item) and locale.gettext("This looks unhealthy, sure you want to drink it?")
    or locale.gettext("This looks unhealthy, sure you want to eat it?")
  if user:is_npc() or not gapi.query_yn(question) then return 0 end

  if item:has_flag(flag_acid) and (user:has_trait(trait_acidproof) or user:has_trait(trait_acidblood)) then
    tell(user, { kind = MsgType.bad, text = locale.gettext("Blech, that tastes gross!") })
    -- Takes back the harm that drinking this acid does.
    user:mod_stored_kcal(-10 * user:nutrition_for(item))
    user:mod_thirst(item:get_quench() + 20)
    local healthy = -item:get_type():obj():slot_comestible().healthy
    user:mod_healthy_mod(healthy, healthy)
    local lasts, fades_after = TimeDuration.from_hours(1), TimeDuration.from_minutes(30)
    user:add_morale(morale_food_bad, -item:get_comestible_fun(), 60, lasts, fades_after, false, item:get_type():obj())
  else
    tell(user, { kind = MsgType.bad, text = locale.gettext("Blech, that burns your throat!") })
    user:mod_pain(gapi.rng(32, 64))
    user:add_effect(effect_poison, TimeDuration.from_minutes(15))
    user:apply_damage(nil, body_torso:int_id(), gapi.rng(4, 12), false)
    user:vomit()
  end
  return charges_to_use(item)
end

---@param params ItemUseParams
items.BLECH_BECAUSE_UNCLEAN = function(params)
  local user = params.user
  if user:is_avatar() and not user:has_enchantment_flag(EnchantmentFlagId.new("CONSUME_UNCLEAN")) then
    local question = is_drink(params.item) and locale.gettext("This looks unclean, sure you want to drink it?")
      or locale.gettext("This looks unclean, sure you want to eat it?")
    if not gapi.query_yn(question) then return 0 end
  end
  return charges_to_use(params.item)
end

---@param params ItemUseParams
items.ADRENALINE_INJECTOR = function(params)
  local user = params.user
  if user:is_npc() and user:get_effect_dur(effect_adrenaline) >= TimeDuration.from_minutes(3) then return 0 end
  user:mod_moves(-moves_per_second)
  user:add_msg_player_or_npc(
    MsgType.neutral,
    locale.gettext("You inject yourself with adrenaline."),
    locale.gettext("<npcname> injects themselves with adrenaline.")
  )
  helpers.keep_syringe(user, params.item)
  if user:has_effect(effect_adrenaline) then
    tell(user, { kind = MsgType.bad, text = locale.gettext("Your heart spasms!") })
    -- The health itself, not what it moves towards.
    user:mod_healthy(-20)
  end
  user:add_effect(effect_adrenaline, TimeDuration.from_minutes(2))
  return charges_to_use(params.item)
end

---Whether the character carries or wields the item without wearing it.
---@param user Character
---@param item Item
---@return boolean
local is_only_carried = function(user, item) return user:get_item_position(item) >= -1 end

---@param params ItemUseParams
items.STIMPACK = function(params)
  local user = params.user
  if is_only_carried(user, params.item) then
    tell(user, {
      kind = MsgType.info,
      text = locale.gettext("You must wear the stimulant delivery system before you can activate it."),
    })
    return 0
  end
  if not params.item:ammo_sufficient() then
    tell(user, { kind = MsgType.info, text = locale.gettext("The stimulant delivery system is empty.") })
    return 0
  end
  tell(user, { text = locale.gettext("You inject yourself with the stimulants.") })
  -- Intensity is 2 here because intensity 1 is the comedown.
  user:add_effect(effect_stimpack, TimeDuration.from_minutes(25), nil, 2)
  user:mod_painkiller(2)
  user:mod_stim(20)
  user:mod_fatigue(-100)
  user:set_stamina(user:get_stamina_max())
  return charges_to_use(params.item)
end

---@param params ItemUseParams
items.RADGLOVE = function(params)
  local user = params.user
  if is_only_carried(user, params.item) then
    tell(user, {
      kind = MsgType.info,
      text = locale.gettext("You must wear the radiation biomonitor before you can activate it."),
    })
    return 0
  end
  if not params.item:units_sufficient(user) then
    tell(user, { kind = MsgType.info, text = locale.gettext("The radiation biomonitor needs batteries to function.") })
    return 0
  end
  ---The avatar reads the first text, and an NPC says the second.
  ---@param text string
  ---@param speech string
  local report = function(text, speech)
    if user:is_npc() then
      user:as_npc():say(speech)
    else
      tell(user, { kind = MsgType.info, text = text })
    end
  end
  tell(user, { text = locale.gettext("You activate your radiation biomonitor.") })
  local rad = user:get_rad()
  if rad >= 1 then
    tell(user, { kind = MsgType.warning, text = locale.gettext("You are currently irradiated.") })
    report(
      string.format(locale.gettext("Your radiation level: %d mSv."), rad),
      string.format(locale.gettext("It says here that my radiation level is %d mSv."), rad)
    )
  else
    report(locale.gettext("You are not currently irradiated."), locale.gettext("It says I'm not irradiated"))
  end
  tell(user, { text = locale.gettext("Have a nice day!") })
  return charges_to_use(params.item)
end

---Offers to pour a drawn liquid elsewhere, and else leaves it in the syringe. Liquid that the player
---starts to drink or pour is lost if some of it stays.
---@param syringe Item
---@param liquid Item
---@return integer
local keep_drawn = function(syringe, liquid)
  local _, handled = gapi.handle_liquid(liquid, 1)
  if not handled then syringe:put_in(liquid) end
  return charges_to_use(syringe)
end

---@param syringe Item
---@param user Character
---@return integer
local keep_acid = function(syringe, user)
  if one_in(3) then
    if syringe:mod_damage(1000, DamageType.DT_ACID) then
      local text = locale.gettext("…but acidic blood melts the %s, destroying it!")
      tell(user, { kind = MsgType.info, text = string.format(text, name_of(syringe)) })
      syringe:detach()
      return 0
    end
    local text = locale.gettext("…but acidic blood damages the %s!")
    tell(user, { kind = MsgType.info, text = string.format(text, name_of(syringe)) })
  end
  return keep_drawn(syringe, gapi.create_item(item_acid, -1))
end

---The first corpse on the tile that the player agrees to draw blood from. Stops at one that has none.
---@param user Character
---@return Item?
local choose_corpse = function(user)
  for _, corpse in ipairs(gapi.get_map():get_items_at(user:get_pos_ms()):items()) do
    if corpse:is_corpse() then
      if not corpse:get_mtype():obj():get_blood_item() then
        local text = locale.gettext("The %s doesn't seem to have any blood to draw.")
        tell(user, { kind = MsgType.info, text = string.format(text, name_of(corpse)) })
        return nil
      end
      if corpse:has_flag(flag_bled) then
        local text = locale.gettext("That %s has already been bled dry.")
        tell(user, { kind = MsgType.info, text = string.format(text, name_of(corpse)) })
        return nil
      end
      if gapi.query_yn(string.format(locale.gettext("Draw blood from %s?"), corpse:get_colored_name())) then
        return corpse
      end
    end
  end
end

---@param params ItemUseParams
items.BLOOD_DRAW = function(params)
  local user = params.user
  local syringe = params.item
  if user:is_npc() then return 0 end
  if user:is_mounted() then
    tell(user, { kind = MsgType.info, text = locale.gettext("You cannot do that while mounted.") })
    return 0
  end
  if not syringe:is_container_empty() then
    tell(user, { kind = MsgType.info, text = string.format(locale.gettext("That %s is full!"), name_of(syringe)) })
    return 0
  end

  local corpse = choose_corpse(user)
  if corpse then
    local text = locale.gettext("You drew blood from the %s…")
    -- Nothing tracks how much blood a corpse has left.
    if one_in(10) then
      corpse:set_flag(flag_bled)
      text = locale.gettext("You drained the last dregs of blood from the %s…")
    end
    tell(user, { kind = MsgType.info, text = string.format(text, name_of(corpse)) })
    local kind = corpse:get_mtype():obj()
    local field = kind:get_blood_type()
    if field and field:obj().has_acid then return keep_acid(syringe, user) end
    local blood = gapi.create_item(assert(kind:get_blood_item()), -1)
    blood:set_age(corpse:age())
    return keep_drawn(syringe, blood)
  end

  if gapi.query_yn(locale.gettext("Draw your own blood?")) then
    tell(user, { kind = MsgType.info, text = locale.gettext("You drew your own blood…") })
    helpers.mod_hunger(user, 10)
    user:mod_thirst(10)
    user:mod_pain(3)
    return keep_drawn(syringe, gapi.create_item(item_blood, -1))
  end
  return charges_to_use(syringe)
end

---Only a mission of the Robofac intercom needs this.
---@param params ItemUseParams
items.MIND_SPLICER = function(params)
  local user = params.user
  if user:is_mounted() then
    tell(user, { kind = MsgType.info, text = locale.gettext("You cannot do that while mounted.") })
    return 0
  end
  local question = locale.gettext("Use the mind splicer kit on the %s?")
  for _, corpse in ipairs(gapi.get_map():get_items_at(user:get_pos_ms()):items()) do
    if
      corpse:get_type() == item_splicer_corpse
      and gapi.query_yn(string.format(question, corpse:get_colored_name()))
    then
      local card = user:is_avatar()
        and gapi.choose_item({
          title = locale.gettext("Select storage media"),
          filter = function(item) return item:get_type() == item_data_card end,
        })
      if not card then
        gapi.add_msg(MsgType.info, locale.gettext("Nevermind."))
        return 0
      end
      -- Skill in first aid and dexterity save time.
      local minutes = 150 - 20 * (user:get_skill_level(skill_firstaid) - 1) - 10 * (user:get_dex() - 8)
      user:assign_lua_activity({
        type = activity_mind_splicer,
        duration = TimeDuration.from_minutes(math.max(30, minutes)),
        targets = { card },
      })
      return charges_to_use(params.item)
    end
  end
  gapi.add_msg(
    MsgType.info,
    string.format(locale.gettext("There's nothing to use the %s on here."), name_of(params.item))
  )
  return 0
end

return items
