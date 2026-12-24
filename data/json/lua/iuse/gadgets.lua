-- Uses of tools, toys, traps and pet food, by the id that items name in `use_action`.

local helpers = require("lua/iuse/helpers")
local charges_to_use, name_of, one_in, tell = helpers.charges_to_use, helpers.name_of, helpers.one_in, helpers.tell
local dice, fill, is_diving, is_riding = helpers.dice, helpers.fill, helpers.is_diving, helpers.is_riding

local activity_game = ActivityTypeId.new("ACT_GENERIC_GAME")
local activity_haircut = ActivityTypeId.new("ACT_HAIRCUT")
local activity_shave = ActivityTypeId.new("ACT_SHAVE")
local body_hand = BodyPartTypeId.new("hand_r")
local body_torso = BodyPartTypeId.new("torso")
local category_cattle = MutationCategoryTraitId.new("CATTLE")
local effect_blind = EffectTypeId.new("blind")
local effect_docile = EffectTypeId.new("docile")
local effect_infected = EffectTypeId.new("infected")
local effect_onfire = EffectTypeId.new("onfire")
local effect_pet = EffectTypeId.new("pet")
local effect_strong_antibiotic = EffectTypeId.new("strong_antibiotic")
local effect_weak_antibiotic = EffectTypeId.new("weak_antibiotic")
local effect_well_fed = EffectTypeId.new("well_fed")
local field_fire = FieldTypeId.new("fd_fire")
local field_tindalos_rift = FieldTypeId.new("fd_tindalos_rift")
local flag_no_repair = JsonFlagId.new("NO_REPAIR")
local flag_radio_activation = JsonFlagId.new("RADIO_ACTIVATION")
local flag_radio_mod = JsonFlagId.new("RADIO_MOD")
local flag_radio_modable = JsonFlagId.new("RADIO_MODABLE")
local flag_radiocaritem = JsonFlagId.new("RADIOCARITEM")
local flag_solarpack_on = JsonFlagId.new("SOLARPACK_ON")
local furniture_ladder = FurnId.new("f_ladder")
local item_arrow_lit = ItypeId.new("arrow_flamming")
local item_canister_empty = ItypeId.new("canister_empty")
local item_cow_bell = ItypeId.new("cow_bell")
local item_fire = ItypeId.new("fire")
local item_spiral_stone = ItypeId.new("spiral_stone")
local item_water = ItypeId.new("water")
local item_water_clean = ItypeId.new("water_clean")
local mon_blob = MonsterTypeId.new("mon_blob")
local mon_dog_thing = MonsterTypeId.new("mon_dog_thing")
local mon_hologram = MonsterTypeId.new("mon_hologram")
local mon_vortex = MonsterTypeId.new("mon_vortex")
local morale_music = MoraleTypeDataId.new("morale_music")
local skill_mechanics = SkillId.new("mechanics")
local skill_melee = SkillId.new("melee")
local trait_feral = MutationBranchId.new("PROF_FERAL")
local trap_goo = TrapId.new("tr_goo")
local trap_portal = TrapId.new("tr_portal")

local radio_signals = {
  JsonFlagId.new("RADIOSIGNAL_1"),
  JsonFlagId.new("RADIOSIGNAL_2"),
  JsonFlagId.new("RADIOSIGNAL_3"),
}

local moves_per_second = 100
-- Damage of an item that is worse by one step.
local damage_per_level = 1000
local max_skill_to_practice = 99

local uses = {}

---@param x integer
---@param y integer
---@return TripointRelMs
local offset = function(x, y) return TripointRelMs.new(x, y, 0) end

---Lets an NPC react to pet food in its mouth.
---@param user Character
---@param opts { food: Item, person: Npc }
local feed_person = function(user, opts)
  local food, person = opts.food, opts.person
  if not gapi.query_yn(locale.gettext("Are you sure you want to feed a person the pet food?")) then
    tell(user, { text = locale.gettext("Never mind.") })
    return
  end
  tell(user, { text = fill(locale.gettext("You put your %1$s into %2$s's mouth!"), name_of(food), person.name) })
  if person:is_ally(user) or gapi.x_in_y(9, 10) then
    person:say(
      locale.gettext(
        "Okay, but please, don't give me this again.  I don't want to eat pet food in the cataclysm all day."
      )
    )
  else
    tell(user, { text = fill(locale.gettext("%s knocks it out from your hand!"), person.name) })
    person:make_angry()
  end
  user:consume_charges(food, 1)
end

---Whether a monster that needs a tamer of its kind trusts the user.
---@param user Character
---@param groups MutationBranchId[][]
---@return boolean
local is_trusted = function(user, groups)
  local trusted = true
  -- Only the last group counts.
  for _, group in ipairs(groups) do
    trusted = false
    for _, trait in ipairs(group) do
      trusted = trusted or user:has_trait(trait)
    end
  end
  return trusted
end

---Why the monster does not take the food, or nil if it does.
---@param user Character
---@param opts { food: Item, monster: Monster }
---@return string?
local refusal_of = function(user, opts)
  local food, monster = opts.food, opts.monster
  local kind = monster:get_type():obj()
  -- Feral survivors don't get to tame normal critters.
  if user:has_trait(trait_feral) then
    return fill(locale.gettext("You reach for the %s, but it recoils away from you!"), kind:nname(1))
  end
  if not kind:eats_pet_food(food) then
    return fill(locale.gettext("The %s doesn't want that kind of food."), kind:nname(1))
  end
  local taming = kind:get_pet_food()
  if not is_trusted(user, taming.tamer_traits) then
    return fill(locale.gettext("The %s does not trust your kind."), kind:nname(1))
  end
  if taming.min_skill > 0 and user:get_skill_level(taming.skill) < taming.min_skill then
    return fill(
      locale.gettext("You are not skilled enough to tame the %s (requires %s %d)."),
      monster:get_name(),
      taming.skill:obj():name(),
      taming.min_skill
    )
  end
end

---@param user Character
---@param opts { food: Item, monster: Monster }
local feed_monster = function(user, opts)
  local food, monster = opts.food, opts.monster
  local kind = monster:get_type()
  if monster:is_hallucination() then
    tell(user, { text = fill(locale.gettext("You try to feed the %s some %s, but it vanishes!"), kind:obj():nname(1), name_of(food)) })
    monster:die(nil)
    return
  end
  local refusal = refusal_of(user, opts)
  if refusal then
    tell(user, { text = refusal })
    return
  end

  if kind == mon_dog_thing then
    local bite = DamageInstance.new(DamageType.DT_CUT, gapi.rng(1, 10), 0, 1, 1)
    user:deal_damage(monster, body_hand:int_id(), bite)
    tell(user, { kind = MsgType.bad, text = locale.gettext("You want to feed it the pet food, but it bites your fingers!") })
    if one_in(5) then
      tell(user, { text = locale.gettext("Apparently it's more interested in your flesh than the pet food in your hand!") })
      user:consume_charges(food, 1)
      return
    end
  end

  local name = monster:get_name()
  local is_fed = monster:has_effect(effect_well_fed)
  if
    is_fed
    and monster.friendly == -1
    and monster:has_effect(effect_pet)
    and not gapi.query_yn(fill(locale.gettext("The %s is already well-fed.  Feed it anyway?"), name))
  then
    tell(user, { text = locale.gettext("Never mind.") })
    return
  end
  tell(user, { text = fill(locale.gettext("You feed your %1$s to the %2$s."), name_of(food), name) })
  local feed = kind:obj():get_pet_food().feed
  tell(user, { text = fill(feed ~= "" and feed or locale.gettext("The %1$s is your pet now!"), name) })
  monster:make_pet(user)
  -- A well-fed animal breeds, gives milk, grows and heals better.
  monster:add_effect(effect_well_fed, TimeDuration.from_hours(24))
  if not is_fed then
    tell(user, { kind = MsgType.good, text = fill(locale.gettext("The %s looks healthier and more productive."), name) })
  end
  user:consume_charges(food, 1)
  monster:on_pet_bonding(user)
end

---@param params ItemUseParams
uses.PETFOOD = function(params)
  local user, food = params.user, params.item
  if not food:is_comestible() then
    tell(user, { text = fill(locale.gettext("You doubt someone would want to eat %1$s."), name_of(food)) })
    return 0
  end
  local pos = gapi.choose_adjacent(fill(locale.gettext("Tame which animal with the %s?"), name_of(food)))
  if not pos then return 0 end
  user:mod_moves(-moves_per_second)
  local person = gapi.get_npc_at(pos)
  local monster = gapi.get_monster_at(pos, true)
  if person then
    feed_person(user, { food = food, person = person })
  elseif monster then
    feed_monster(user, { food = food, monster = monster })
  else
    tell(user, { text = locale.gettext("There is nothing to be fed here.") })
  end
  return 0
end

---Makes a radio signal set off another item.
---@param params ItemUseParams
uses.RADIO_MOD = function(params)
  local user = params.user
  if user:is_npc() then return 0 end
  local item = gapi.choose_item({
    title = locale.gettext("Modify what?"),
    filter = function(it) return it:has_flag(flag_radio_modable) end,
  })
  if not item then
    tell(user, { text = locale.gettext("You do not have that item!") })
    return 0
  end
  local colors = { locale.gettext('"Red"'), locale.gettext('"Blue"'), locale.gettext('"Green"') }
  local menu = UiList.new()
  menu:text(locale.gettext("Which signal should activate the item?"))
  for i, color in ipairs(colors) do
    menu:add(i, color)
  end
  local choice = menu:query()
  local signal, color = radio_signals[choice], colors[choice]
  if not signal or not color then return 0 end
  if item:has_flag(flag_radio_mod) and item:has_flag(signal) then
    tell(user, { text = locale.gettext("This item has been modified this way already.") })
    return 0
  end
  user:remove_radio_mod(item)
  tell(user, { text = fill(
      locale.gettext("You modify your %1$s to listen for %2$s activation signal on the radio."),
      name_of(item),
      color
    ) })
  for _, flag in ipairs({ flag_radio_activation, flag_radiocaritem, flag_radio_mod, signal }) do
    item:set_flag(flag)
  end
  return 1
end

---The first mod in a tool that comes off.
---@param tool Item
---@return Item?
local find_removable_mod = function(tool)
  for _, mod in ipairs(tool:get_contents()) do
    if mod:is_toolmod() and not mod:is_irremovable() then return mod end
  end
end

---@param params ItemUseParams
uses.REMOVE_ALL_MODS = function(params)
  local user = params.user
  local tool = gapi.inv_map_splice({
    title = locale.gettext("Remove mods from tool?"),
    failure = locale.gettext("You don't have any modified tools."),
    radius = 1,
    check = function(found) return find_removable_mod(found.item) ~= nil or found.item:has_flag(flag_radio_mod) end,
  })
  if not tool then
    gapi.add_msg(MsgType.info, locale.gettext("Never mind."))
    return 0
  end
  -- Unloading asks the player.
  if tool:ammo_remaining() > 0 and not (user:is_avatar() and gapi.unload_item(tool)) then return 0 end
  local mod = find_removable_mod(tool)
  if mod then
    gapi.add_msg(MsgType.info, fill(locale.gettext("You remove the %s from the tool."), name_of(mod)))
    user:i_add_or_drop(mod:detach())
  end
  user:remove_radio_mod(tool)
  return 0
end

---@param user Character
---@param critter Monster
local spray_monster = function(user, critter)
  local is_seen = gapi.get_avatar():sees(critter)
  local tell_seen = function(text)
    if is_seen then tell(user, { text = fill(text, critter:name(1)) }) end
  end
  critter:mod_moves(-2 * moves_per_second)
  local is_blinded = one_in(2) and critter:has_flag(MonsterFlag.SEES)
  if is_blinded then critter:add_effect(effect_blind, TimeDuration.from_seconds(gapi.rng(60, 120))) end
  tell_seen(locale.gettext("The %s is sprayed!"))
  if is_blinded then tell_seen(locale.gettext("The %s looks blinded.")) end
  if critter:get_type():obj().phase == Phase.liquid then
    tell_seen(locale.gettext("The %s is frozen!"))
    critter:apply_damage(user, body_torso:int_id(), gapi.rng(20, 60), false)
    critter:set_speed_base(critter:get_speed_base() // 2)
  end
end

---@param params ItemUseParams
uses.EXTINGUISHER = function(params)
  local user = params.user
  if not params.item:ammo_sufficient() then return 0 end
  local pos = gapi.choose_adjacent(locale.gettext("Spray where?"))
  if not pos then return 0 end
  user:mod_moves(-2 * moves_per_second)
  local map = gapi.get_map()
  map:mod_field_int_at(pos, field_fire:int_id(), -gapi.rng(2, 3))
  local critter = gapi.get_monster_at(pos, true)
  if critter then spray_monster(user, critter) end
  local target = gapi.get_creature_at(pos, true)
  if target and target:has_effect(effect_onfire) then target:remove_effect(effect_onfire) end
  -- A little of it reaches the tile behind.
  if map:is_passable(pos) then
    local from = user:get_pos_ms()
    local behind = pos + offset(pos.x - from.x, pos.y - from.y)
    map:mod_field_int_at(behind, field_fire:int_id(), math.min(-gapi.rng(0, 1) + gapi.rng(0, 1), 0))
  end
  return charges_to_use(params.item)
end

---@param params ItemUseParams
uses.TAZER = function(params)
  local user, item = params.user, params.item
  if not item:units_sufficient(user) then return 0 end
  local pos = params.pos
  if pos == user:get_pos_ms() then
    local chosen = gapi.choose_adjacent(locale.gettext("Shock where?"))
    if not chosen then return 0 end
    pos = chosen
  end
  if pos == user:get_pos_ms() then
    tell(user, { kind = MsgType.info, text = locale.gettext("Umm.  No.") })
    return 0
  end
  local target = gapi.get_creature_at(pos, true)
  if not target then
    tell(user, { text = locale.gettext("There's nothing to zap there!") })
    return 0
  end
  local name = target:disp_name(false, false)
  local person = gapi.get_npc_at(pos, true)
  if
    person
    and not person:is_enemy()
    and user:is_avatar()
    and not gapi.query_yn(fill(locale.gettext("Really shock %s?"), name))
  then
    return 0
  end
  user:mod_moves(-moves_per_second)

  -- Dexterity and melee skill help to hit.
  local aim = math.floor(3 + user.dex_cur / 2.5 + user:get_skill_level(skill_melee) * 2)
  if dice(aim, 10) < dice(math.floor(target:get_dodge()), 10) then
    user:add_msg_player_or_npc(
      MsgType.neutral,
      fill(locale.gettext("You attempt to shock %s, but miss."), name),
      fill(locale.gettext("<npcname> attempts to shock %s, but misses."), name)
    )
  else
    local shock = DamageInstance.new(DamageType.DT_ELECTRIC, gapi.rng(5, 25), 0, 1, 1)
    if target:deal_damage(user, body_torso:int_id(), shock):total_damage() > 0 then
      user:add_msg_player_or_npc(
        MsgType.good,
        fill(locale.gettext("You shock %s!"), name),
        fill(locale.gettext("<npcname> shocks %s!"), name)
      )
    else
      user:add_msg_player_or_npc(
        MsgType.warning,
        fill(locale.gettext("You unsuccessfully attempt to shock %s!"), name),
        fill(locale.gettext("<npcname> unsuccessfully attempts to shock %s!"), name)
      )
    end
  end
  if person then person:on_attacked(user) end
  return charges_to_use(item)
end

---Turns into the item with `_on` after its id.
---@param params ItemUseParams
uses.UNPACK_ITEM = function(params)
  local user, item = params.user, params.item
  if is_diving(user) then return 0 end
  user:mod_moves(-10 * moves_per_second)
  tell(user, { text = fill(locale.gettext("You unpack your %s for use."), name_of(item)) })
  item:convert(ItypeId.new(item:get_type():str() .. "_on"))
  item:deactivate()
  return 0
end

---The type that an unpacked or unfolded item folds back into, or its own type if it has no other.
---@param item Item
---@return ItypeId
local folded_type = function(item) return ItypeId.new((item:get_type():str():gsub("_on$", ""))) end

---@param params ItemUseParams
uses.PACK_ITEM = function(params)
  local user, item = params.user, params.item
  if is_diving(user) then return 0 end
  -- Worn items have positions below -1.
  if user:get_item_position(item) < -1 then
    tell(user, { kind = MsgType.info, text = fill(locale.gettext("You can't pack your %s until you take it off."), name_of(item)) })
    return 0
  end
  local folded = folded_type(item)
  if folded == item:get_type() then
    gdebug.debugmsg("no item type to turn it into (" .. item:get_type():str() .. ")!")
    return 0
  end
  user:mod_moves(-10 * moves_per_second)
  tell(user, { text = fill(locale.gettext("You pack your %s for storage."), name_of(item)) })
  item:convert(folded)
  item:deactivate()
  return 0
end

---The bionic that takes power over a cable.
---@param user Character
---@return BionicDataId?
local cable_bionic = function(user)
  for _, bionic in ipairs(user:get_bionics()) do
    if bionic:obj().is_remote_fueled then return bionic end
  end
end

---@param params ItemUseParams
uses.SOLARPACK = function(params)
  local user, item = params.user, params.item
  local bionic = cable_bionic(user)
  if not bionic then
    tell(user, { text = locale.gettext("You have no cable charging system to plug it in, so you leave it alone.") })
    return 0
  end
  if not user:has_active_bionic(bionic) then
    tell(user, { text = locale.gettext("Activate your cable charging system to take advantage of it.") })
  end
  if item:is_armor() and not user:is_worn(item) then
    tell(user, { text = fill(locale.gettext("You need to wear the %1$s before you can unfold it."), name_of(item)) })
    return 0
  end
  if user:worn_with_flag(flag_solarpack_on, BodyPartTypeId.NULL_ID():int_id()) then
    tell(user, { text = fill(locale.gettext("You cannot use the %1$s with another of it's kind."), name_of(item)) })
    return 0
  end
  tell(user, { text = locale.gettext("You unfold solar array from the pack.  You still need to connect it with a cable.") })
  item:convert(ItypeId.new(item:get_type():str() .. "_on"))
  return 0
end

---@param params ItemUseParams
uses.SOLARPACK_OFF = function(params)
  local user, item = params.user, params.item
  tell(user, { text = user:is_worn(item) and locale.gettext("You unplug and fold your portable solar array into the pack.")
      or locale.gettext("You fold your portable solar array into the pack.") })
  item:convert(folded_type(item))
  item:deactivate()
  return 0
end

---@param params ItemUseParams
uses.WATER_PURIFIER = function(params)
  local user = params.user
  -- One charge purifies 2 L, which is 8 charges of water.
  local water_per_charge = 8
  if is_riding(user) then return 0 end
  local container = gapi.inv_map_splice({
    title = locale.gettext("Purify what?"),
    failure = locale.gettext("You don't have water to purify."),
    radius = 1,
    check = function(found)
      local content = found.item:get_contents()[1]
      return content ~= nil and content:get_type() == item_water
    end,
  })
  local water = container and container:get_contents()[1]
  if not water then
    tell(user, { kind = MsgType.info, text = locale.gettext("You do not have that item!") })
    return 0
  end
  local charges = math.max(water.charges // water_per_charge, 1)
  if not params.item:units_sufficient(user, charges) then
    tell(user, { kind = MsgType.info, text = locale.gettext("That volume of water is too large to purify.") })
    return 0
  end
  user:mod_moves(-2 * moves_per_second)
  water:convert(item_water_clean)
  water.poison = 0
  return charges
end

---Lights one arrow.
---@param params ItemUseParams
uses.ARROW_FLAMABLE = function(params)
  local user, item = params.user, params.item
  if is_diving(user) then return 0 end
  if not user:use_charges_if_avail(item_fire, 1) then
    tell(user, { kind = MsgType.info, text = locale.gettext("You need a source of fire!") })
    return 0
  end
  tell(user, { text = locale.gettext("You light the arrow!") })
  user:mod_moves(-moves_per_second)
  if item.charges == 1 then
    item:convert(item_arrow_lit)
    return 0
  end
  local lit = gapi.create_item(item_arrow_lit, 1)
  lit:set_age(item:age())
  user:add_item(lit)
  return 1
end

---@param params ItemUseParams
uses.PORTAL = function(params)
  local user = params.user
  if not params.item:ammo_sufficient() or is_riding(user) then return 0 end
  local x, y = gapi.rng(-2, 2), gapi.rng(-2, 2)
  gapi.get_map():set_trap_at(user:get_pos_ms() + offset(x, y), trap_portal:int_id())
  return charges_to_use(params.item)
end

---Finds a random tile up to two tiles from the user in at most ten tries.
---@param user Character
---@param is_wanted fun(pos: TripointBubMs): boolean
---@return TripointBubMs? pos
---@return integer tries
local find_near = function(user, is_wanted)
  for try = 1, 10 do
    local x, y = gapi.rng(-2, 2), gapi.rng(-2, 2)
    local pos = user:get_pos_ms() + offset(x, y)
    if is_wanted(pos) then return pos, try end
  end
  return nil, 10
end

---Lets living goo out of its canister, onto somebody or onto the ground.
---@param params ItemUseParams
uses.CAN_GOO = function(params)
  local user, item = params.user, params.item
  local map = gapi.get_map()
  local you = gapi.get_avatar()
  local pos, tries = find_near(user, function(p) return map:is_passable(p) end)
  -- The tenth try comes too late.
  if not pos or tries == 10 then
    gapi.add_msg(locale.gettext("Nothing happens."))
    return 0
  end
  local critter = gapi.get_monster_at(pos)
  if critter then
    if you:sees(pos) then
      gapi.add_msg(fill(locale.gettext("Black goo emerges from the canister and envelopes a %s!"), critter:name(1)))
    end
    critter:poly(mon_blob)
    critter:set_speed_base(critter:get_speed_base() - gapi.rng(5, 25))
    critter:set_hp(critter:get_speed())
  else
    if you:sees(pos) then gapi.add_msg(locale.gettext("Living black goo emerges from the canister!")) end
    local goo = gapi.place_critter_around(mon_blob, pos, 0)
    if goo then goo.friendly = -1 end
  end
  if gapi.x_in_y(3, 4) then
    local pit = find_near(
      user,
      function(p) return map:is_passable(p) and map:get_trap_at(p):str_id():is_null() end
    )
    if pit then
      if you:sees(pit) then
        gapi.add_msg(MsgType.warning, locale.gettext("A nearby splatter of goo forms into a goo pit."))
      end
      map:set_trap_at(pit, trap_goo:int_id())
    end
  end
  if item.charges <= charges_to_use(item) then
    item.charges = 0
    item:convert(item_canister_empty)
    return 0
  end
  return charges_to_use(item)
end

---Calls a friendly vortex three tiles away.
---@param params ItemUseParams
uses.VORTEX = function(params)
  local user, item = params.user, params.item
  local places = {}
  for i = -3, 3 do
    for _, place in ipairs({ { -3, i }, { 3, i }, { i, -3 }, { i, 3 } }) do
      table.insert(places, place)
    end
  end
  local vortex ---@type Monster?
  while #places > 0 and not vortex do
    local x, y = table.unpack(table.remove(places, gapi.rng(1, #places)))
    vortex = gapi.place_critter_around(mon_vortex, user:get_pos_ms() + offset(x, y), 0)
  end
  if vortex then
    tell(user, { kind = MsgType.warning, text = locale.gettext("Air swirls all over…") })
    user:mod_moves(-moves_per_second)
    vortex.friendly = -1
  else
    tell(user, { kind = MsgType.warning, text = locale.gettext("Air swirls around you for a moment.") })
  end
  item:convert(item_spiral_stone)
  return charges_to_use(item)
end

---Opens a rift in each corner nearby.
---@param params ItemUseParams
uses.CALL_OF_TINDALOS = function(params)
  local map = gapi.get_map()
  for _, pos in ipairs(map:points_in_radius(params.user:get_pos_ms(), 12)) do
    if map:is_cornerfloor(pos) then
      map:add_field_at(pos, field_tindalos_rift:int_id(), 3, TimeDuration.from_turns(0))
      gapi.add_msg(MsgType.info, locale.gettext("You hear a low-pitched echoing howl."))
    end
  end
  return charges_to_use(params.item)
end

---Sends out a hologram that walks away and draws attention.
---@param params ItemUseParams
uses.DIRECTIONAL_HOLOGRAM = function(params)
  local user, item = params.user, params.item
  if item:is_armor() and not user:is_worn(item) then
    tell(user, { text = fill(locale.gettext("You need to wear the %1$s before activating it."), name_of(item)) })
    return 0
  end
  local pos = gapi.choose_adjacent(locale.gettext("Choose hologram direction."))
  if not pos then return 0 end
  local hologram = gapi.place_critter_around(mon_hologram, pos, 0)
  if not hologram then
    tell(user, { kind = MsgType.info, text = locale.gettext("Can't create a hologram there.") })
    return 0
  end
  local from = user:get_pos_ms()
  local distance = 48
  hologram.friendly = -1
  hologram:add_effect(effect_docile, TimeDuration.from_hours(1))
  hologram.wandf = -30
  hologram:set_summon_time(TimeDuration.from_seconds(60))
  hologram:set_move_target(from + offset(distance * (pos.x - from.x), distance * (pos.y - from.y)))
  user:mod_moves(-1)
  return charges_to_use(item)
end

---@param params ItemUseParams
uses.LADDER = function(params)
  local user = params.user
  if is_riding(user) then return 0 end
  local pos = gapi.choose_adjacent(locale.gettext("Put the ladder where?"))
  if not pos then return 0 end
  local map = gapi.get_map()
  local is_open = map:is_passable(pos) or map:has_flag_at("LIQUID", pos)
  if not is_open or gapi.get_creature_at(pos) or not map:get_furn_at(pos):str_id():is_null() then
    tell(user, { kind = MsgType.bad, text = locale.gettext("Can't place it there.") })
    return 0
  end
  tell(user, { text = locale.gettext("You set down the ladder.") })
  user:mod_moves(-5 * moves_per_second)
  map:set_furn_at(pos, furniture_ladder:int_id())
  return 1
end

---@param params ItemUseParams
uses.MOP = function(params)
  local user = params.user
  local map = gapi.get_map()
  local is_blind = user:is_blind()
  local mopped = 0
  for _, pos in ipairs(gapi.closest_points_first(user:get_pos_ms(), 1)) do
    if (not is_blind or one_in(3)) and map:mop_spills(pos) then mopped = mopped + 1 end
  end
  if is_blind then
    tell(user, { kind = MsgType.info, text = locale.gettext("You move the mop around, unsure whether it's doing any good.") })
  elseif mopped == 0 then
    tell(user, { kind = MsgType.bad, text = locale.gettext("There's nothing to mop there.") })
  else
    tell(user, { kind = MsgType.info, text = locale.gettext("You mop up the spill.") })
  end
  user:mod_moves(-150 * mopped)
  return charges_to_use(params.item)
end

---@param params ItemUseParams
uses.WEAK_ANTIBIOTIC = function(params)
  local user = params.user
  user:add_msg_player_or_npc(
    MsgType.neutral,
    locale.gettext("You take some weak antibiotics."),
    locale.gettext("<npcname> takes some weak antibiotics.")
  )
  if user:has_effect(effect_infected) and not user:has_effect(effect_weak_antibiotic) then
    tell(user, { kind = MsgType.good, text = locale.gettext("The throbbing of the infection diminishes.  Slightly.") })
  end
  user:add_effect(effect_weak_antibiotic, TimeDuration.from_hours(12))
  return charges_to_use(params.item)
end

---@param params ItemUseParams
uses.STRONG_ANTIBIOTIC = function(params)
  local user = params.user
  user:add_msg_player_or_npc(
    MsgType.neutral,
    locale.gettext("You take some strong antibiotics."),
    locale.gettext("<npcname> takes some strong antibiotics.")
  )
  if user:has_effect(effect_infected) and not user:has_effect(effect_strong_antibiotic) then
    tell(user, { kind = MsgType.good, text = locale.gettext("You feel much better - almost entirely.") })
  end
  user:add_effect(effect_strong_antibiotic, TimeDuration.from_hours(12))
  return charges_to_use(params.item)
end

---@param params ItemUseParams
uses.SHAVEKIT = function(params)
  local user = params.user
  if is_riding(user) then return 0 end
  if params.item:ammo_sufficient() then
    user:assign_lua_activity({ type = activity_shave, duration = TimeDuration.from_minutes(5) })
  else
    tell(user, { text = locale.gettext("You need soap to use this.") })
  end
  return charges_to_use(params.item)
end

---@param params ItemUseParams
uses.HAIRKIT = function(params)
  if is_riding(params.user) then return 0 end
  params.user:assign_lua_activity({ type = activity_haircut, duration = TimeDuration.from_minutes(30) })
  return charges_to_use(params.item)
end

---@param params ItemUseParams
uses.PLAY_GAME = function(params)
  local user, item = params.user, params.item
  if gapi.query_yn(fill(locale.gettext("Play a game with the %s?"), name_of(item))) then
    tell(user, { text = locale.gettext("You start playing.") })
    user:assign_lua_activity({
      type = activity_game,
      duration = TimeDuration.from_minutes(30),
      name = "gaming",
      item_position = user:get_item_position(item),
    })
  end
  return 0
end

---@param params ItemUseParams
uses.DOLLCHAT = function(params)
  local user, item = params.user, params.item
  if not item:units_sufficient(user) then
    tell(user, { kind = MsgType.info, text = fill(locale.gettext("The %s's batteries are dead."), name_of(item)) })
    return 0
  end
  local pos = user:get_pos_ms()
  local id = item:get_type():str()
  local line = gapi.get_speech(id)
  gapi.sound({
    pos = pos,
    volume = line.volume,
    category = "electronic_speech",
    text = line.text,
    id = "speech",
    variant = id,
  })
  -- Nobody reads about sounds from where they stand.
  if user:can_hear(pos, line.volume) then
    tell(user, { text = fill(locale.gettext('You hear "%s"'), line.text) })
  end
  return charges_to_use(item)
end

---@param params ItemUseParams
uses.BELL = function(params)
  local user, item = params.user, params.item
  local is_cow_bell = item:get_type() == item_cow_bell
  gapi.sound({
    pos = user:get_pos_ms(),
    volume = is_cow_bell and "70 dB" or "40 dB",
    category = "music",
    text = is_cow_bell and locale.gettext("Clank!  Clank!") or locale.gettext("Ring!  Ring!"),
    id = "misc",
    variant = is_cow_bell and "cow_bell" or "bell",
  })
  if is_cow_bell and not user:is_deaf() then
    -- The more of a cow the user is, the more it enjoys this.
    local cow = 1 + (user.mutation_category_level[category_cattle] or 0) // 8
    if gapi.x_in_y(cow, 1 + cow) then
      user:add_morale(
        morale_music,
        1,
        15 * math.min(10, cow),
        TimeDuration.from_hours(1),
        TimeDuration.from_minutes(30),
        false,
        nil
      )
    end
  end
  return charges_to_use(item)
end

---Eats the seed.
---@param params ItemUseParams
uses.SEED = function(params)
  local question = locale.gettext("Sure you want to eat the %s?  You could plant it in a mound of dirt.")
  if params.user:is_npc() or gapi.query_yn(fill(question, params.item:get_colored_name())) then
    return charges_to_use(params.item)
  end
  return 0
end

---Rolls a die, which gets its number of sides from the first roll.
---@param params ItemUseParams
uses.RPGDIE = function(params)
  local user, die = params.user, params.item
  if is_riding(user) then return 0 end
  local sides = math.floor(die:get_var_num("die_num_sides", 0))
  if sides == 0 then
    local kinds = { 4, 6, 8, 10, 12, 20, 50 }
    sides = kinds[gapi.rng(1, #kinds)] or 6
    die:set_var_str("die_num_sides", tostring(sides))
  end
  local roll = gapi.rng(1, sides)
  --~ %1$d: roll number, %2$d: side number of a die, %3$s: die item name
  local text = locale.pgettext("dice", "You roll a %1$d on your %2$d sided %3$s")
  tell(user, { text = fill(text, roll, sides, name_of(die)) })
  if roll == sides then gapi.add_msg(MsgType.good, locale.gettext("Critical!")) end
  return 0
end

---@param params ItemUseParams
uses.COIN_FLIP = function(params)
  tell(params.user, { kind = MsgType.info, text = fill(locale.gettext("You flip a %s."), name_of(params.item)) })
  tell(params.user, { kind = MsgType.info, text = one_in(2) and locale.gettext("Heads!") or locale.gettext("Tails!") })
  return 0
end

---@param params ItemUseParams
uses.MAGIC_8_BALL = function(params)
  local user, ball = params.user, params.item
  local answers = {
    [MsgType.good] = {
      locale.gettext("It is certain."),
      locale.gettext("It is decidedly so."),
      locale.gettext("Without a doubt."),
      locale.gettext("Yes - definitely."),
      locale.gettext("You may rely on it."),
      locale.gettext("As I see it, yes."),
      locale.gettext("Most likely."),
      locale.gettext("Outlook good."),
      locale.gettext("Yes."),
      locale.gettext("Signs point to yes."),
    },
    [MsgType.info] = {
      locale.gettext("Reply hazy, try again."),
      locale.gettext("Ask again later."),
      locale.gettext("Better not tell you now."),
      locale.gettext("Cannot predict now."),
      locale.gettext("Concentrate and ask again."),
    },
    [MsgType.bad] = {
      locale.gettext("Don't count on it."),
      locale.gettext("My reply is no."),
      locale.gettext("My sources say no."),
      locale.gettext("Outlook not so good."),
      locale.gettext("Very doubtful."),
    },
  }
  tell(user, { kind = MsgType.info, text = fill(locale.gettext("You ask the %s, then flip it."), name_of(ball)) })
  local choice = gapi.rng(1, 20)
  for _, mood in ipairs({ MsgType.good, MsgType.info, MsgType.bad }) do
    local answer = answers[mood][choice]
    if answer then
      tell(user, { kind = mood, text = fill(locale.gettext("The %s says: %s"), name_of(ball), answer) })
      return 0
    end
    choice = choice - #answers[mood]
  end
  return 0
end

---Moves for work of this many seconds in the light here.
---@param user Character
---@param seconds integer
---@return integer
local fine_work = function(user, seconds)
  -- The small part makes up for the fewer digits of the factor.
  return math.floor(seconds * user:fine_detail_vision_mod() + 0.00001) * moves_per_second
end

---@param params ItemUseParams
uses.GUN_REPAIR = function(params)
  local user = params.user
  local skill = user:get_skill_level(skill_mechanics)
  if not params.item:units_sufficient(user) or is_diving(user) or is_riding(user) then return 0 end
  if skill < 2 then
    tell(user, { kind = MsgType.info, text = locale.gettext("You need a mechanics skill of 2 to use this repair kit.") })
    return 0
  end
  local gun = gapi.choose_item({ title = locale.gettext("Select the firearm to repair") })
  if not gun then
    tell(user, { kind = MsgType.info, text = locale.gettext("You do not have that item!") })
    return 0
  end
  if not gun:is_firearm() then
    tell(user, { kind = MsgType.info, text = locale.gettext("That isn't a firearm!") })
    return 0
  end
  if gun:has_flag(flag_no_repair) then
    tell(user, { kind = MsgType.info, text = fill(locale.gettext("You cannot repair your %s."), name_of(gun)) })
    return 0
  end
  local damage = gun:get_damage()
  if damage <= gun:get_min_damage() then
    tell(user, { kind = MsgType.info, text = fill(locale.gettext("You cannot improve your %s any more this way."), name_of(gun)) })
    return 0
  end
  if damage <= 0 and skill < 8 then
    tell(user, { kind = MsgType.info, text = fill(locale.gettext("Your %s is already in peak condition."), name_of(gun)) })
    tell(user, { kind = MsgType.info, text = locale.gettext("With a higher mechanics skill, you might be able to improve it.") })
    return 0
  end

  local before = gun:durability_indicator(true)
  local seconds = damage <= 0 and 20 or damage > damage_per_level and 10 or 5
  gapi.sound({
    pos = user:get_pos_ms(),
    volume = damage <= 0 and "50 dB" or "60 dB",
    category = "activity",
    text = locale.gettext("crunch"),
    id = "tool",
    variant = "repair_kit",
  })
  user:mod_moves(-fine_work(user, seconds))
  user:practice(skill_mechanics, 10, max_skill_to_practice, false)
  if damage <= 0 or damage > damage_per_level then
    gun:mod_damage(-damage_per_level)
  else
    gun:set_damage(0)
  end
  local name, after = gun:tname(1, false, 0), gun:durability_indicator(true)
  if damage <= 0 then
    tell(user, { kind = MsgType.good, text = fill(locale.gettext("You accurize your %s."), name) })
  elseif damage > damage_per_level then
    tell(user, { kind = MsgType.good, text = fill(locale.gettext("You repair your %s!  ( %s-> %s)"), name, before, after) })
  else
    tell(user, { kind = MsgType.good, text = fill(locale.gettext("You repair your %s completely!  ( %s-> %s)"), name, before, after) })
  end
  return charges_to_use(params.item)
end

return uses
