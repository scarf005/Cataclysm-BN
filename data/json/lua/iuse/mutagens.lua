-- Uses of purifiers, marloss and mycus fruit, by the id that items name in `use_action`.

local helpers = require("lua/iuse/helpers")
local charges_to_use, name_of, one_in, tell = helpers.charges_to_use, helpers.name_of, helpers.one_in, helpers.tell

local category_mycus = MutationCategoryTraitId.new("MYCUS")
local effect_fungus = EffectTypeId.new("fungus")
local effect_spores = EffectTypeId.new("spores")
local mon_spore = MonsterTypeId.new("mon_spore")
local morale_marloss = MoraleTypeDataId.new("morale_marloss")
local trait_m_dependent = MutationBranchId.new("M_DEPENDENT")
local trait_marloss = MutationBranchId.new("MARLOSS")
local trait_marloss_avoid = MutationBranchId.new("MARLOSS_AVOID")
local trait_marloss_blue = MutationBranchId.new("MARLOSS_BLUE")
local trait_marloss_yellow = MutationBranchId.new("MARLOSS_YELLOW")
local trait_nopain = MutationBranchId.new("NOPAIN")
local trait_prof_feral = MutationBranchId.new("PROF_FERAL")
local trait_thresh_marloss = MutationBranchId.new("THRESH_MARLOSS")
local trait_thresh_mycus = MutationBranchId.new("THRESH_MYCUS")

-- The kinds of marloss, and what eating each makes addicted to.
local marloss_kinds = {
  { trait = trait_marloss, addiction = "marloss_r" },
  { trait = trait_marloss_blue, addiction = "marloss_b" },
  { trait = trait_marloss_yellow, addiction = "marloss_y" },
}

local uses = {}

---@param user Character
---@param opts { bonus: integer, max: integer }
local delight = function(user, opts)
  local lasts, fades_after = TimeDuration.from_hours(1), TimeDuration.from_minutes(30)
  user:add_morale(morale_marloss, opts.bonus, opts.max, lasts, fades_after, false, nil)
end

---Removes `count` random mutations. `on_each` runs after each of them.
---@param user Character
---@param opts { from: MutationBranchId[], count: integer, resisted: string, on_each: fun()? }
local remove_random = function(user, opts)
  local left = {}
  for _, mutation in ipairs(opts.from) do
    table.insert(left, mutation)
  end
  for _ = 1, math.min(opts.count, #left) do
    local mutation = table.remove(left, gapi.rng(1, #left))
    if mutation:obj().purifiable then
      user:remove_mutation(mutation, false)
    else
      tell(user, { kind = MsgType.warning, text = opts.resisted })
    end
    if opts.on_each then opts.on_each() end
  end
end

---@param params ItemUseParams
uses.PURIFIER = function(params)
  local user = params.user
  local rejected = user:take_mutagen(params.item, "consumed_purifier")
  if rejected then return rejected end
  local unlocked = user:get_unlocked_mutations()
  if #unlocked == 0 then
    tell(user, { text = locale.gettext("You feel cleansed.") })
  else
    remove_random(user, {
      from = unlocked,
      count = math.min(4, gapi.rng(1, #unlocked)),
      resisted = locale.gettext("You feel a slight itching inside, but it passes."),
    })
  end
  return charges_to_use(params.item)
end

---@param params ItemUseParams
uses.PURIFY_IV = function(params)
  local user = params.user
  local rejected = user:take_mutagen(params.item, "injected_purifier")
  if rejected then return rejected end
  local unlocked = user:get_unlocked_mutations()
  if #unlocked == 0 then
    tell(user, { text = locale.gettext("You feel cleansed.") })
    return charges_to_use(params.item)
  end
  -- Twice as strong as the drink. It aims at four or more, and hurts more the more it aims at.
  local count = math.min(8, gapi.rng(4, #unlocked))
  remove_random(user, {
    from = unlocked,
    count = count,
    resisted = locale.gettext("You feel a distinct burning inside, but it passes."),
    on_each = function()
      if not user:has_trait(trait_nopain) then
        user:mod_pain(2 * count)
        tell(user, { kind = MsgType.warning, text = locale.gettext("Feels like you're on fire, but you're OK.") })
      end
      helpers.mod_hunger(user, 2 * count)
      user:mod_thirst(2 * count)
      user:mod_fatigue(2 * count)
    end,
  })
  return charges_to_use(params.item)
end

---@param params ItemUseParams
uses.PURIFY_SMART = function(params)
  local user = params.user
  local rejected = user:take_mutagen(params.item, "injected_smart_purifier")
  if rejected then return rejected end
  local choices = {}
  local menu = UiList.new()
  menu:text(locale.gettext("Choose a mutation to purify"))
  for _, mutation in ipairs(user:get_unlocked_mutations()) do
    if mutation:obj().purifiable then
      table.insert(choices, mutation)
      menu:add(#choices, mutation:obj():name())
    end
  end
  if #choices == 0 then
    tell(user, { text = locale.gettext("You don't have any mutations to purify.") })
    return 0
  end
  local chosen = choices[menu:query()]
  if not chosen then return 0 end
  tell(user, {
    text = locale.gettext("You inject the purifier.  The liquid thrashes inside the tube and goes down reluctantly."),
  })
  user:remove_mutation(chosen, false)
  user:mod_pain(3)
  helpers.keep_syringe(user, params.item)
  return charges_to_use(params.item)
end

---Turns a tile into fungal ground, or now and then into a marloss bush.
---@param map Map
---@param pos TripointBubMs
local marlossify = function(map, pos)
  if
    one_in(25)
    and map:get_ter_at(pos):obj():get_movecost() ~= 0
    and map:get_furn_at(pos):str_id():str() == "f_null"
    and not map:has_ter_flag_at("DEEP_WATER", pos)
  then
    map:set_ter_at(pos, TerId.new("t_marloss"):int_id())
    return
  end
  for _ = 1, 25 do
    local was_fungal = map:has_ter_flag_at("FUNGUS", pos)
    map:spread_fungus(pos)
    if was_fungal then return end
  end
end

---Grows fungus around the character, with friendly spores.
---@param user Character
local spread_marloss = function(user)
  local map = gapi.get_map()
  local center = user:get_pos_ms()
  local spores = 0
  for _, pos in ipairs(gapi.closest_points_first(center, 4)) do
    if map:is_passable(pos) then
      local distance = assert(pos:rl_dist(center))
      if gapi.x_in_y(1, distance) then marlossify(map, pos) end
      if not gapi.get_creature_at(pos) and one_in(10 + 5 * distance) and one_in(spores * 2) then
        local spore = gapi.place_critter_around(mon_spore, pos, 0)
        if spore then
          spore.friendly = -1
          spores = spores + 1
        end
      end
    end
  end
end

---@param user Character
local lose_marloss = function(user)
  for _, kind in ipairs(marloss_kinds) do
    user:unset_mutation(kind.trait)
    user:rem_addiction(kind.addiction)
  end
end

---What marloss does to a character that does not carry its kind yet.
---@param params ItemUseParams
---@param trait MutationBranchId
local first_marloss = function(params, trait)
  local user = params.user
  local roll = gapi.rng(1, 12)
  if roll <= 3 then
    tell(user, { text = locale.gettext("It tastes extremely strange!") })
    user:mutate()
    user:mod_pain(2 * gapi.rng(1, 5))
    helpers.mod_hunger(user, 10)
    user:mod_thirst(10)
    user:mod_fatigue(5)
  elseif roll <= 6 then
    tell(user, { kind = MsgType.good, text = locale.gettext("You feel better all over.") })
    user:mod_painkiller(30)
    uses.PURIFIER(params)
    if roll == 6 then user:set_rad(0) end
  elseif roll == 7 then
    tell(user, { kind = MsgType.good, text = locale.gettext("It is delicious, and very filling!") })
    user:set_stored_kcal(user:max_stored_kcal())
  elseif roll == 8 then
    tell(user, { kind = MsgType.bad, text = locale.gettext("You take one bite, and immediately vomit!") })
    user:vomit()
  elseif user:crossed_threshold() or user:has_trait(trait_prof_feral) then
    -- What crossed the threshold fights off the fungus.
    tell(user, {
      kind = MsgType.bad,
      text = locale.gettext(
        "You feel a familiar warmth, but suddenly it surges into an excruciating burn as you convulse, vomiting, and black out…"
      ),
    })
    if user:is_avatar() then gapi.remember("marloss_rejection") end
    user:vomit()
    user:mod_pain(90)
    user:hurtall(gapi.rng(40, 65), nil, true)
    -- Intelligence shortens the sleep.
    user:fall_asleep(TimeDuration.from_minutes(10 * 60 - user.int_cur))
    lose_marloss(user)
    user:set_mutation(trait_marloss_avoid)
  else
    local carried = 0
    for _, kind in ipairs(marloss_kinds) do
      if user:has_trait(kind.trait) then carried = carried + 1 end
    end
    if carried < 2 then
      tell(user, { text = locale.gettext("You feel a strange warmth spreading throughout your body…") })
      user:set_mutation(trait)
      -- One kind cures the craving for itself and causes it for the others.
      for _, kind in ipairs(marloss_kinds) do
        if kind.trait == trait then
          user:rem_addiction(kind.addiction)
        else
          user:add_addiction(kind.addiction, 60)
        end
      end
      return
    end
    tell(user, {
      kind = MsgType.bad,
      text = locale.gettext(
        "You feel a familiar warmth, but suddenly it surges into painful burning as you convulse and collapse to the ground…"
      ),
    })
    -- Intelligence shortens the sleep.
    user:fall_asleep(TimeDuration.from_seconds(40 * 60 - 30 * user.int_cur))
    lose_marloss(user)
    user:set_mutation(trait_thresh_marloss)
    gapi.get_map():set_ter_at(user:get_pos_ms(), TerId.new("t_marloss"):int_id())
    gapi.send_event("crosses_marloss_threshold", user)
    tell(user, {
      kind = MsgType.good,
      text = locale.gettext(
        "You wake up in a marloss bush.  Almost *cradled* in it, actually, as though it grew there for you."
      ),
    })
    tell(user, {
      kind = MsgType.good,
      --~ Beginning to hear the Mycus while conscious: that's it speaking
      text = locale.gettext(
        "unity.  together we have reached the door.  we provide the final key.  now to pass through…"
      ),
    })
  end
end

---@param params ItemUseParams
---@param trait MutationBranchId
---@return integer
local eat_marloss = function(params, trait)
  local user = params.user
  if user:is_npc() then return 0 end
  if user:has_trait(trait_marloss_avoid) then
    tell(user, {
      kind = MsgType.warning,
      --~ "Uh-uh" is a sound used for "nope", "no", etc.
      text = locale.gettext("After what happened that last time?  uh-uh.  You're not eating that alien poison."),
    })
    return 0
  end
  if user:has_trait(trait_thresh_mycus) then
    tell(user, {
      kind = MsgType.info,
      text = locale.gettext("We no longer require this scaffolding.  We reserve it for other uses."),
    })
    return 0
  end

  gapi.send_event("consumes_marloss_item", { character = user, itype = params.item:get_type():str() })
  if not user:has_trait(trait) and not user:has_trait(trait_thresh_marloss) then
    first_marloss(params, trait)
    return charges_to_use(params.item)
  end

  local text =
    locale.gettext("As you eat the %s, you have a near-religious experience, feeling at one with your surroundings…")
  tell(user, { kind = MsgType.good, text = string.format(text, name_of(params.item)) })
  delight(user, { bonus = 100, max = 1000 })
  for _, kind in ipairs(marloss_kinds) do
    if kind.trait ~= trait then user:add_addiction(kind.addiction, 50) end
  end
  user:set_stored_kcal(user:max_stored_kcal())
  spread_marloss(user)
  return charges_to_use(params.item)
end

---@param params ItemUseParams
uses.MARLOSS = function(params) return eat_marloss(params, trait_marloss) end

---@param params ItemUseParams
uses.MARLOSS_SEED = function(params)
  local text = locale.gettext("Sure you want to eat the %s?  You could plant it in a mound of dirt.")
  if not gapi.query_yn(string.format(text, params.item:get_colored_name())) then return 0 end
  return eat_marloss(params, trait_marloss_blue)
end

---@param params ItemUseParams
uses.MARLOSS_GEL = function(params) return eat_marloss(params, trait_marloss_yellow) end

---Makes a character that marloss has prepared one with the Mycus.
---@param params ItemUseParams
local join_mycus = function(params)
  local user = params.user
  ---@param text string
  local feel = function(text) tell(user, { kind = MsgType.good, text = text }) end
  gapi.send_event("crosses_mycus_threshold", user)
  tell(user, { text = locale.gettext("It tastes amazing, and you finish it quickly.") })
  feel(locale.gettext("You feel better all over."))
  user:mod_painkiller(30)
  uses.PURIFIER(params)
  user:set_rad(0)
  user:healall(4)
  feel(locale.gettext("As it settles in, you feel ecstasy radiating through every part of your body…"))
  delight(user, { bonus = 1000, max = 1000 })
  feel(locale.gettext("Your eyes roll back in your head.  Everything dissolves into a blissful haze…"))
  -- Intelligence shortens the sleep.
  user:fall_asleep(TimeDuration.from_minutes(5 * 60 - user.int_cur))
  user:unset_mutation(trait_thresh_marloss)
  user:set_mutation(trait_thresh_mycus)
  user:remove_effect(effect_fungus)
  user:remove_effect(effect_spores)

  -- Each vision follows its popup.
  --~ The Mycus does not use the term (or encourage the concept of) "you".  The PC is a local/native organism, but is now the Mycus.
  --~ It still understands the concept, but uninitelligent fungaloids and mind-bent symbiotes should not need it.
  --~ We are the Mycus.
  gapi.popup(locale.gettext("We welcome into us.  We have endured long in this forbidding world."))
  tell(user, { text = " " })
  feel(locale.gettext("A sea of white caps, waving gently.  A haze of spores wafting silently over a forest."))
  gapi.popup(locale.gettext('The natives have a saying: "E Pluribus Unum."  Out of many, one.'))
  tell(user, { text = " " })
  feel(
    locale.gettext(
      "The blazing pink redness of the berry.  The juices spreading across your tongue, the warmth draping over us like a lover's embrace."
    )
  )
  gapi.popup(
    locale.gettext(
      "We welcome the union of our lines in our local guide.  We will prosper, and unite this world.  Even now, our fruits adapt to better serve local physiology."
    )
  )
  tell(user, { text = " " })
  feel(
    locale.gettext(
      "The sky-blue of the seed.  The nutty, creamy flavors intermingling with the berry, a memory that will never leave us."
    )
  )
  gapi.popup(locale.gettext("As, in time, shall we adapt to better welcome those who have not received us."))
  tell(user, { text = " " })
  feel(
    locale.gettext(
      'The amber-yellow of the sap.  Feel it flowing through our veins, taking the place of the strange, thin red gruel called "blood."'
    )
  )
  gapi.popup(locale.gettext("We are the Mycus."))

  local map = gapi.get_map()
  for _, pos in ipairs(map:points_in_radius(user:get_pos_ms(), 3)) do
    marlossify(map, pos)
  end
  for _, kind in ipairs(marloss_kinds) do
    user:rem_addiction(kind.addiction)
  end
end

---@param params ItemUseParams
uses.MYCUS = function(params)
  local user = params.user
  local used = charges_to_use(params.item)
  if user:is_npc() then return used end
  if user:has_trait(trait_thresh_marloss) then
    join_mycus(params)
  elseif user:has_trait(trait_thresh_mycus) and user:has_trait(trait_m_dependent) then
    user:mod_painkiller(5)
    user:mod_stim(5)
  elseif user:has_trait(trait_thresh_mycus) then
    if not one_in(3) then
      user:mutate_category(category_mycus)
      helpers.mod_hunger(user, 10)
      user:mod_thirst(10)
      user:mod_fatigue(5)
      delight(user, { bonus = 25, max = 200 })
    end
  else
    tell(user, { text = locale.gettext("This tastes really weird!  You're not sure it's good for you…") })
    user:mutate()
    user:mod_pain(2 * gapi.rng(1, 5))
    helpers.mod_hunger(user, 10)
    user:mod_thirst(10)
    user:mod_fatigue(5)
    user:vomit()
    user:mod_healthy_mod(-8, -50)
  end
  return used
end

return uses
