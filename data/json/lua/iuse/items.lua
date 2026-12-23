-- Item uses, by the id that items name in `use_action`.

local activity_meditate = ActivityTypeId.new("ACT_MEDITATE")
local effect_antibiotic = EffectTypeId.new("antibiotic")
local effect_asthma = EffectTypeId.new("asthma")
local effect_bloodworms = EffectTypeId.new("bloodworms")
local effect_boomered = EffectTypeId.new("boomered")
local effect_brainworms = EffectTypeId.new("brainworms")
local effect_contacts = EffectTypeId.new("contacts")
local effect_dermatik = EffectTypeId.new("dermatik")
local effect_docile = EffectTypeId.new("docile")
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
local effect_tapeworm = EffectTypeId.new("tapeworm")
local effect_teargas = EffectTypeId.new("teargas")
local effect_took_antiasthmatic = EffectTypeId.new("took_antiasthmatic")
local effect_took_prozac = EffectTypeId.new("took_prozac")
local effect_took_prozac_bad = EffectTypeId.new("took_prozac_bad")
local effect_took_thorazine = EffectTypeId.new("took_thorazine")
local effect_valium = EffectTypeId.new("valium")
local effect_visuals = EffectTypeId.new("visuals")
local flag_hidden_poison = JsonFlagId.new("HIDDEN_POISON")
local species_zombie = SpeciesTypeId.new("ZOMBIE")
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

---Shows a message only if the user is the avatar.
---@param user Character
---@param kind MsgType
---@param text string
local tell = function(user, kind, text)
  if user:is_avatar() then gapi.add_msg(kind, text) end
end

---@param item Item
---@return integer
local charges_to_use = function(item) return item:get_type():obj():charges_to_use() end

---@param item Item
---@return string
local name_of = function(item) return item:tname(1, true, 0) end

---Refuses the use underwater.
---@param use fun(params: ItemUseParams): integer
---@return fun(params: ItemUseParams): integer
local dry = function(use)
  return function(params)
    if params.user:is_underwater() then
      tell(params.user, MsgType.info, locale.gettext("You can't do that while underwater."))
      return 0
    end
    return use(params)
  end
end

local items = {}

items.ANTICONVULSANT = function(params)
  local user = params.user
  tell(user, MsgType.neutral, locale.gettext("You take some anticonvulsant medication."))
  -- Strength reduces the duration.
  local seconds = 8 * 3600 - user.str_cur * gapi.rng(0, 10 * 60)
  if user:has_trait(trait_tolerance) then seconds = seconds - 3600 end
  if user:has_trait(trait_lightweight) then seconds = seconds + 2 * 3600 end
  user:add_effect(effect_valium, TimeDuration.from_seconds(seconds))
  if user:has_effect(effect_shakes) then
    user:remove_effect(effect_shakes)
    tell(user, MsgType.good, locale.gettext("You stop shaking."))
  end
  return charges_to_use(params.item)
end

items.POISON = function(params)
  local user = params.user
  if user:has_trait(trait_eatdead) then return charges_to_use(params.item) end
  -- NPCs have a magical sense of what is inedible.
  if
    not params.item:has_flag(flag_hidden_poison)
    and (user:is_npc() or not gapi.query_yn(locale.gettext("Are you sure you want to eat this?  It looks poisonous…")))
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
      tell(user, MsgType.neutral, string.format(locale.gettext("You don't do anything with your %s."), name_of(params.item)))
      return 0
    end
    tell(user, MsgType.neutral, string.format(locale.gettext("You replace your current %s."), name_of(params.item)))
    user:remove_effect(effect_contacts)
  elseif user:has_trait(trait_hyperopic) or user:has_trait(trait_myopic) or user:has_trait(trait_ursine_eye) then
    tell(user, MsgType.neutral, string.format(locale.gettext("You put the %s in your eyes."), name_of(params.item)))
  else
    tell(user, MsgType.info, locale.gettext("Your vision is fine already."))
    return 0
  end
  put_in()
  return charges_to_use(params.item)
end)

items.ANTIPARASITIC = dry(function(params)
  local user = params.user
  tell(user, MsgType.neutral, locale.gettext("You take some antiparasitic medication."))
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
        tell(user, MsgType.good, parasite.nopain_text)
      else
        tell(user, parasite.kind, parasite.text)
        if parasite.hurts then user:mod_pain(gapi.rng(8, 24)) end
      end
    end
  end
  return charges_to_use(params.item)
end)

items.ANTIFUNGAL = dry(function(params)
  local user = params.user
  tell(user, MsgType.neutral, locale.gettext("You take some antifungal medication."))
  if user:has_effect(effect_fungus) then
    user:remove_effect(effect_fungus)
    tell(user, MsgType.warning, locale.gettext("You feel a burning sensation under your skin that quickly fades away."))
  end
  if user:has_effect(effect_spores) and not user:has_effect(effect_fungus) then
    tell(user, MsgType.warning, locale.gettext("Your skin grows warm for a moment."))
  end
  return charges_to_use(params.item)
end)

items.ANTIBIOTIC = function(params)
  local user = params.user
  user:add_msg_player_or_npc(
    MsgType.neutral,
    locale.gettext("You take some antibiotics."),
    locale.gettext("<npcname> takes some antibiotics.")
  )
  if user:has_effect(effect_infected) and not user:has_effect(effect_antibiotic) then
    tell(
      user,
      MsgType.good,
      locale.gettext("Maybe just placebo effect, but you feel a little better as the dose settles in.")
    )
  end
  user:add_effect(effect_antibiotic, TimeDuration.from_hours(12))
  return charges_to_use(params.item)
end

items.EYEDROPS = dry(function(params)
  local user = params.user
  local item = params.item
  if item.charges < charges_to_use(item) then
    tell(user, MsgType.neutral, string.format(locale.gettext("You're out of %s."), name_of(item)))
    return 0
  end
  tell(user, MsgType.neutral, string.format(locale.gettext("You use your %s."), name_of(item)))
  user:mod_moves(-10 * moves_per_second)
  if user:has_effect(effect_boomered) then
    user:remove_effect(effect_boomered)
    tell(user, MsgType.good, locale.gettext("You wash the slime from your eyes."))
  end
  return charges_to_use(item)
end)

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
    tell(user, MsgType.bad, locale.gettext("You feel completely exhausted."))
    user:mod_fatigue(50)
  else
    tell(user, MsgType.warning, locale.gettext("You feel a bit wobbly."))
  end
  return charges_to_use(params.item)
end

items.PROZAC = function(params)
  local user = params.user
  if user:has_effect(effect_took_prozac) then
    user:mod_stim(3)
  else
    user:add_effect(effect_took_prozac, TimeDuration.from_hours(12))
  end
  if gapi.rng(0, 15) == 0 then -- adverse reaction, same duration as the prozac effect
    tell(user, MsgType.warning, locale.gettext("You suddenly feel hollow inside."))
    user:add_effect(effect_took_prozac_bad, user:get_effect_dur(effect_took_prozac))
  end
  return charges_to_use(params.item)
end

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

items.JET_INJECTOR = function(params)
  local user = params.user
  if not params.item:ammo_sufficient() then
    tell(user, MsgType.info, locale.gettext("The jet injector is empty."))
    return 0
  end
  tell(user, MsgType.neutral, locale.gettext("You inject yourself with the jet injector."))
  -- Intensity is 2 here because intensity 1 is the comedown.
  user:add_effect(effect_jetinjector, TimeDuration.from_minutes(20), nil, 2)
  user:mod_painkiller(20)
  user:mod_stim(10)
  user:healall(20)
  if user:has_effect(effect_jetinjector) and user:get_effect_dur(effect_jetinjector) > TimeDuration.from_minutes(20) then
    tell(user, MsgType.warning, locale.gettext("Your heart is beating alarmingly fast!"))
  end
  return charges_to_use(params.item)
end

items.MEDITATE = function(params)
  local user = params.user
  if user:is_mounted() then
    tell(user, MsgType.info, locale.gettext("You cannot do that while mounted."))
    return 0
  end
  if user:has_trait(trait_spiritual) then
    user:assign_lua_activity({ type = activity_meditate, duration = TimeDuration.from_minutes(20) })
  else
    local text = locale.gettext("This %s probably meant a lot to someone at one time.")
    tell(user, MsgType.neutral, string.format(text, name_of(params.item)))
  end
  return charges_to_use(params.item)
end

items.PHEROMONE = function(params)
  local user = params.user
  local pos = params.pos
  if not params.item:ammo_sufficient() then return 0 end
  if user:is_underwater() then
    tell(user, MsgType.info, locale.gettext("You can't do that while underwater."))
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
  tell(user, MsgType.neutral, locale.gettext("You blow your dog whistle."))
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
      if heard then tell(user, MsgType.neutral, string.format(text, critter:get_name())) end
    end
  end
  return charges_to_use(params.item)
end)

return items
