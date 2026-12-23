-- Turns and ends of the activities that name one of these keys as `on_turn` or `on_finish` in
-- player_activities.jsonc.

local body_part_mouth = BodyPartTypeId.new("mouth")
local effect_ai_waiting = EffectTypeId.new("ai_waiting")
local effect_sheared = EffectTypeId.new("sheared")
local effect_tied = EffectTypeId.new("tied")
local flag_forage_hallu = JsonFlagId.new("FORAGE_HALLU")
local flag_forage_poison = JsonFlagId.new("FORAGE_POISON")
local flag_hidden_hallu = JsonFlagId.new("HIDDEN_HALLU")
local flag_hidden_poison = JsonFlagId.new("HIDDEN_POISON")
local item_log = ItypeId.new("log")
local item_nail = ItypeId.new("nail")
local item_plank = ItypeId.new("2x4")
local item_splinter = ItypeId.new("splinter")
local item_stick_long = ItypeId.new("stick_long")
local item_wool_staple = ItypeId.new("wool_staple")
local morale_feeling_good = MoraleTypeDataId.new("morale_feeling_good")
local morale_haircut = MoraleTypeDataId.new("morale_haircut")
local morale_play_with_pet = MoraleTypeDataId.new("morale_play_with_pet")
local morale_shave = MoraleTypeDataId.new("morale_shave")
local skill_fabrication = SkillId.new("fabrication")
local skill_survival = SkillId.new("survival")
local trait_stocky_troglo = MutationBranchId.new("STOCKY_TROGLO")

local moves_per_second = 100
-- The fatigue at which a character is dead tired.
local fatigue_dead_tired = 383
local max_planks_per_log = 10

-- An average sheep gives about 10 pounds of wool.
local wool_per_sheep = 22

-- By season_index: spring, summer, autumn, winter.
local forage_seasons = { [0] = "spring", "summer", "autumn", "winter" }

---@param chance integer
---@return boolean
local one_in = function(chance) return gapi.rng(0, chance - 1) == 0 end

---@param opts { user: Character, text: string, morale: MoraleTypeDataId, bonus: integer, hours: integer }
local groom = function(opts)
  if opts.user:is_avatar() then gapi.add_msg(opts.text) end
  opts.user:add_morale(
    opts.morale,
    opts.bonus,
    opts.bonus,
    TimeDuration.from_hours(opts.hours),
    TimeDuration.from_minutes(3),
    false,
    nil
  )
end

---@param user Character
---@param bonus integer
---@param max integer
local feel_good = function(user, bonus, max)
  user:add_morale(
    morale_feeling_good,
    bonus,
    max,
    TimeDuration.from_hours(1),
    TimeDuration.from_minutes(30),
    false,
    nil
  )
end

---The animal that the activity works on.
---@param params LuaActivityCallbackParams
---@return Monster?
local get_animal = function(params) return params.pos and gapi.get_monster_at(gapi.get_map():abs_to_bub(params.pos)) end

---Frees an animal that was tied only for this activity.
---@param params LuaActivityCallbackParams
---@param animal Monster
local untie = function(params, animal)
  if params.activity.str_values[1] == "temp_tie" then animal:remove_effect(effect_tied) end
end

---Puts the items of a group at the feet of the forager.
---@param user Character
---@param group string
---@return Item[]
local find_items = function(user, group)
  local found = gapi.get_map():create_item_group_at(user:get_pos_ms(), group)
  for _, item in ipairs(found) do
    gapi.add_msg(MsgType.good, string.format(locale.gettext("You found: %s!"), item:tname(1, true, 0)))
  end
  return found
end

---@param item Item
local spoil_forage = function(item)
  if item:has_flag(flag_forage_poison) and one_in(10) then
    item:set_flag(flag_hidden_poison)
    item.poison = gapi.rng(2, 7)
  end
  if item:has_flag(flag_forage_hallu) and not item:has_flag(flag_hidden_poison) and one_in(10) then
    item:set_flag(flag_hidden_hallu)
  end
end

---Tires the worker. The other keys say how many seconds of work cost one point.
---@param user Character
---@param moves integer
---@param seconds { kcal: integer, thirst: integer, fatigue: integer, stamina: integer }
local tire = function(user, moves, seconds)
  local points = function(per_point) return math.max(1, moves // (per_point * moves_per_second)) end
  user:mod_stored_kcal(-points(seconds.kcal))
  user:mod_thirst(points(seconds.thirst))
  user:mod_fatigue(points(seconds.fatigue))
  user:mod_stamina(-points(seconds.stamina))
end

---Tires the avatar for digging. The length of the activity already counts strength, terrain and helpers.
---@param params LuaActivityCallbackParams
local tire_digger = function(params)
  if not params.user:is_avatar() then return end
  local moves = params.activity.moves_total
  if params.user:has_trait(trait_stocky_troglo) then moves = moves // 2 end
  tire(params.user, moves, { kcal = 45, thirst = 360, fatigue = 180, stamina = 5 })
end

---Moves of work left for one worker when up to three others help.
---@param user Character
---@param moves integer
---@return integer
local share_work = function(user, moves) return moves * (10 - #user:get_crafting_helpers(3)) // 10 end

---@param params LuaActivityCallbackParams
---@param opts { id: string, variant: string, volume: integer, clip_volume: integer?, clip_percent: integer?, category: string, text: string }
local make_noise = function(params, opts)
  local pos = gapi.abs_to_bub(params.pos)
  local percent = opts.clip_percent or gapi.get_heard_volume(pos, opts.clip_volume or opts.volume)
  gapi.play_activity_sound(opts.id, opts.variant, percent)
  -- A sound each turn would be too much.
  if not gapi.once_every(TimeDuration.from_minutes(1)) then return end
  gapi.sound({
    pos = pos,
    volume = opts.volume,
    category = opts.category,
    text = opts.text,
    id = opts.id,
    variant = opts.variant,
    source = params.user,
  })
end

---Marks an item as the result of work on many tiles, for the later steps of that work.
---@param user Character
---@param item Item
local mark_result = function(user, item) item:set_var_str("activity_var", user.name) end

---@param params LuaActivityCallbackParams
---@param text string
---@param npc_text string
local finish_mining = function(params, text, npc_text)
  local user = params.user
  local map = gapi.get_map()
  local pos = gapi.abs_to_bub(params.pos)
  tire_digger(params)
  params.activity:set_to_null()
  user:add_msg_player_or_npc(MsgType.good, text, npc_text)
  if map:has_furn_flag_at("MINEABLE", pos) then
    map:destroy_furn(pos, true)
  else
    map:destroy(pos, true)
  end
  local tool = params.activity.tools[1]
  if tool then
    user:consume_charges(tool, tool:ammo_required())
  else
    gdebug.log_error("mining: the tool is gone")
  end
  if user:resume_multi_activity() then
    for _, item in pairs(map:get_items_at(pos):items()) do
      mark_result(user, item)
    end
  end
end

---@param pos TripointBubMs
---@param id ItypeId
---@param count integer
local create_items = function(pos, id, count)
  for _ = 1, count do
    gapi.get_map():create_item_at(pos, id, -1)
  end
end

local activities = {}

---@param params LuaActivityCallbackParams
activities.SHAVE_FINISH = function(params)
  groom({
    user = params.user,
    text = locale.gettext("You open up your kit and shave."),
    morale = morale_shave,
    bonus = 8,
    hours = 4,
  })
end

---@param params LuaActivityCallbackParams
activities.HAIRCUT_FINISH = function(params)
  groom({
    user = params.user,
    text = locale.gettext("You give your hair a trim."),
    morale = morale_haircut,
    bonus = 3,
    hours = 8,
  })
end

---@param params LuaActivityCallbackParams
activities.FORAGE_FINISH = function(params)
  local user = params.user
  local map = gapi.get_map()
  local bush = map:abs_to_bub(params.pos)
  -- The forager may have been moved away from the bush.
  if user:get_pos_ms():square_dist(bush) > 1 then return end

  local season = forage_seasons[gapi.current_turn():season_index()]
  local roll = gapi.rng(1, 100)
  map:set_ter_at(bush, TerId.new("t_underbrush_harvested_" .. season):int_id())

  local found_something = false
  -- Survival helps more than perception. Both also shorten the search.
  if roll < user:get_skill_level(skill_survival) * 3 + user:get_per() - 2 then
    for _, item in ipairs(find_items(user, "forage_" .. season)) do
      spoil_forage(item)
      found_something = true
    end
  end
  if one_in(10) and #find_items(user, "trash_forest") > 0 then found_something = true end
  if not found_something then gapi.add_msg(locale.gettext("You didn't find anything.")) end

  -- Intelligence limits what foraging can teach. An empty bush teaches as much as a full one.
  local max_skill = user:get_int() // 2 + 1
  user:practice(skill_survival, gapi.rng(1, 2 * max_skill), max_skill, false)
end

---@param params LuaActivityCallbackParams
activities.SHEAR_FINISH = function(params)
  local shears = params.activity.targets[1]
  local animal = get_animal(params)
  if not shears or not animal then
    gdebug.log_error("shearing: the shears or the animal are gone")
    return
  end

  local map = gapi.get_map()
  for _ = 1, wool_per_sheep do
    map:create_item_at(params.user:get_pos_ms(), item_wool_staple, -1)
  end
  animal:add_effect(effect_sheared, gapi.season_length())
  untie(params, animal)

  local shears_type = shears:get_type():obj()
  if shears_type:can_have_charges() then params.user:consume_charges(shears, shears_type:charges_to_use()) end
end

---@param params LuaActivityCallbackParams
activities.MILK_FINISH = function(params)
  local animal = get_animal(params)
  if not animal then
    gdebug.log_error("milking: the animal is gone")
    return
  end

  -- An animal that gives milk has only the milk as ammo.
  for milk in pairs(animal:get_type():obj():starting_ammo()) do
    local charges = animal:get_ammo(milk) or 0
    if charges <= 0 then break end
    local left = gapi.handle_liquid(gapi.create_item(milk, charges))
    animal:set_ammo(milk, left)
    if left == 0 then gapi.add_msg(string.format(locale.gettext("The %s's udders run dry."), animal:get_name())) end
    break
  end
  untie(params, animal)
end

---@param params LuaActivityCallbackParams
activities.WAIT_FINISH = function(params)
  if params.user:is_avatar() then gapi.add_msg(locale.gettext("You finish waiting.")) end
end

---@param params LuaActivityCallbackParams
activities.WAIT_NPC_FINISH = function(params)
  if not params.user:is_avatar() then return end
  gapi.add_msg(string.format(locale.gettext("%s finishes with you…"), params.activity.str_values[1]))
end

---@param params LuaActivityCallbackParams
activities.SOCIALIZE_FINISH = function(params)
  if not params.user:is_avatar() then return end
  gapi.add_msg(string.format(locale.gettext("%s finishes chatting with you."), params.activity.str_values[1]))
end

---@param params LuaActivityCallbackParams
activities.MEDITATE_FINISH = function(params)
  if params.user:is_avatar() then
    gapi.add_msg(MsgType.good, locale.gettext("You pause to engage in spiritual contemplation."))
  end
  feel_good(params.user, 5, 10)
end

---@param params LuaActivityCallbackParams
activities.PLAY_WITH_PET_FINISH = function(params)
  local pet = params.activity.monsters[1]
  if pet then pet:remove_effect(effect_ai_waiting) end
  params.user:add_morale(
    morale_play_with_pet,
    gapi.rng(3, 10),
    10,
    TimeDuration.from_hours(5),
    TimeDuration.from_minutes(25),
    false,
    nil
  )
  if params.user:is_avatar() then
    local text = locale.gettext("Playing with your %s has lifted your spirits a bit.")
    gapi.add_msg(MsgType.good, string.format(text, params.activity.str_values[1]))
  end
end

---Takes ten minutes at any speed. Morale grows each minute, and much less without a charge.
---@param params LuaActivityCallbackParams
activities.VIBE_TURN = function(params)
  local user = params.user
  local tool = params.activity.tools[1]
  if user:get_part_encumbrance(body_part_mouth) >= 30 then
    params.activity.moves_left = 0
    gapi.add_msg(MsgType.bad, locale.gettext("You have trouble breathing, and stop."))
  end
  if gapi.once_every(TimeDuration.from_minutes(1)) then
    user:mod_fatigue(1)
    if tool and tool:ammo_remaining() > 0 then
      tool:ammo_consume(1, user:get_pos_ms())
      feel_good(user, 3, 40)
      if tool:ammo_remaining() == 0 then
        local text = locale.gettext("The %s runs out of batteries.")
        gapi.add_msg(MsgType.info, string.format(text, tool:tname(1, true, 0)))
      end
    else
      feel_good(user, 1, 40)
    end
  end
  if user:get_fatigue() >= fatigue_dead_tired then
    params.activity.moves_left = 0
    gapi.add_msg(MsgType.info, locale.gettext("You're too tired to continue."))
  end
end

---@param params LuaActivityCallbackParams
activities.VIBE_FINISH = function(params)
  if params.user:is_avatar() then gapi.add_msg(MsgType.good, locale.gettext("You feel much better.")) end
  feel_good(params.user, 10, 40)
end

---@param params LuaActivityCallbackParams
activities.CLEAR_RUBBLE_FINISH = function(params)
  local map = gapi.get_map()
  local pos = gapi.abs_to_bub(params.pos)
  local rubble = map:get_furn_at(pos):obj()
  if params.user:is_avatar() then
    gapi.add_msg(MsgType.info, string.format(locale.gettext("You clear up the %s."), rubble:name()))
  end
  map:create_item_group_at(pos, rubble:bash_drop_group())
  map:set_furn_at(pos, FurnId.new("f_null"):int_id())
end

---@param params LuaActivityCallbackParams
activities.BURROW_TURN = function(params)
  make_noise(params, {
    id = "activity",
    variant = "burrow",
    volume = 65,
    clip_volume = 70,
    category = "movement",
    --~ Sound of a Rat mutant burrowing!
    text = locale.gettext("ScratchCrunchScrabbleScurry."),
  })
end

---@param params LuaActivityCallbackParams
activities.BURROW_FINISH = function(params)
  tire_digger(params)
  params.activity:set_to_null()
  if params.user:is_avatar() then gapi.add_msg(MsgType.good, locale.gettext("You finish burrowing.")) end
  gapi.get_map():destroy(gapi.abs_to_bub(params.pos), true)
end

---@param params LuaActivityCallbackParams
activities.PICKAXE_TURN = function(params)
  make_noise(params, {
    id = "tool",
    variant = "pickaxe",
    volume = 90,
    clip_volume = 80,
    category = "destructive_activity",
    --~ Sound of a Pickaxe at work!
    text = locale.gettext("CHNK!  CHNK!  CHNK!"),
  })
end

---@param params LuaActivityCallbackParams
activities.PICKAXE_FINISH = function(params)
  finish_mining(params, locale.gettext("You finish digging."), locale.gettext("<npcname> finishes digging."))
end

---@param params LuaActivityCallbackParams
activities.JACKHAMMER_TURN = function(params)
  make_noise(params, {
    id = "tool",
    variant = "jackhammer",
    volume = 130,
    category = "destructive_activity",
    --~ Sound of a jackhammer at work!
    text = locale.gettext("TATATATATATATAT!"),
  })
end

---@param params LuaActivityCallbackParams
activities.JACKHAMMER_FINISH = function(params)
  finish_mining(params, locale.gettext("You finish drilling."), locale.gettext("<npcname> finishes drilling."))
end

---@param params LuaActivityCallbackParams
activities.CHURN_FINISH = function(params)
  if params.user:is_avatar() then gapi.add_msg(locale.gettext("You finish churning up the earth here.")) end
  gapi.get_map():set_ter_at(gapi.abs_to_bub(params.pos), TerId.new("t_dirtmound"):int_id())
  params.user:resume_multi_activity()
end

---@param params LuaActivityCallbackParams
activities.FILL_PIT_TURN = function(params)
  make_noise(params, {
    id = "tool",
    variant = "shovel",
    volume = 60,
    clip_percent = 100,
    category = "activity",
    --~ Sound of a shovel filling a pit or mound at work!
    text = locale.gettext("hsh!"),
  })
end

---@param params LuaActivityCallbackParams
activities.FILL_PIT_FINISH = function(params)
  local map = gapi.get_map()
  local pos = gapi.abs_to_bub(params.pos)
  local pit = map:get_ter_at(pos):obj()
  map:set_ter_at(pos, pit.fill_result:int_id())
  tire(
    params.user,
    share_work(params.user, pit.fill_minutes * 60 * moves_per_second),
    { kcal = 20, thirst = 180, fatigue = 90, stamina = 15 }
  )
  if params.user:is_avatar() then
    gapi.add_msg(MsgType.good, string.format(locale.gettext("You finish filling up %s."), pit:name()))
  end
end

---@param params LuaActivityCallbackParams
activities.PRY_NAILS_TURN = function(params)
  gapi.play_activity_sound("tool", "hammer", gapi.get_heard_volume(gapi.abs_to_bub(params.pos), 70))
end

---@param params LuaActivityCallbackParams
activities.PRY_NAILS_FINISH = function(params)
  local user = params.user
  local map = gapi.get_map()
  local pos = gapi.abs_to_bub(params.pos)
  local boards = map:get_ter_at(pos):obj()
  if user:is_avatar() then gapi.add_msg(locale.gettext("You pry out the nails from the terrain.")) end
  user:practice(skill_fabrication, 1, 1, false)
  local nails, planks = table.unpack(boards:nail_pull_items())
  map:create_item_at(user:get_pos_ms(), item_nail, nails)
  create_items(user:get_pos_ms(), item_plank, planks)
  map:set_ter_at(pos, boards.nail_pull_result:int_id())
end

---@param params LuaActivityCallbackParams
activities.CHOP_TURN = function(params)
  make_noise(params, {
    id = "tool",
    variant = "axe",
    volume = 85,
    category = "activity",
    --~ Sound of a wood chopping tool at work!
    text = locale.gettext("CHK!"),
  })
end

---@param params LuaActivityCallbackParams
activities.CHOP_LOGS_FINISH = function(params)
  local user = params.user
  local map = gapi.get_map()
  local pos = gapi.abs_to_bub(params.pos)
  local wood = map:get_ter_at(pos):obj():str_id():str()
  local yields = {}
  if wood == "t_trunk" then
    yields = { { item_log, gapi.rng(2, 3) }, { item_stick_long, gapi.rng(0, 1) } }
  elseif wood == "t_stump" then
    yields = { { item_log, gapi.rng(0, 2) }, { item_splinter, gapi.rng(5, 15) } }
  end
  for _, yield in ipairs(yields) do
    local id, count = table.unpack(yield)
    for _ = 1, count do
      local item = gapi.create_item(id, -1)
      mark_result(user, item)
      map:add_item(pos, item)
    end
  end
  map:set_ter_at(pos, TerId.new("t_dirt"):int_id())
  if user:is_avatar() then gapi.add_msg(MsgType.good, locale.gettext("You finish chopping wood.")) end

  local tool = params.activity.tools[1]
  if not tool then
    gdebug.log_error("chopping logs: the tool is gone")
    return
  end
  tire(
    user,
    share_work(user, user:chop_moves(tool)),
    { kcal = 80, thirst = 720, fatigue = 360, stamina = 10 }
  )
  user:resume_multi_activity()
end

---@param params LuaActivityCallbackParams
activities.CHOP_PLANKS_FINISH = function(params)
  local user = params.user
  local pos = gapi.abs_to_bub(params.pos)
  local tell = function(...)
    if user:is_avatar() then gapi.add_msg(...) end
  end
  -- Fabrication gives more planks from a log.
  local planks = math.modf(gapi.normal_roll(2 + user:get_skill_level(skill_fabrication), 1))
  planks = math.tointeger(planks)
  local wasted = max_planks_per_log - planks
  local splinters = gapi.rng(wasted, wasted * 3)
  planks = math.min(planks, max_planks_per_log)
  if planks > 0 then
    create_items(pos, item_plank, planks)
    tell(MsgType.good, string.format(locale.gettext("You produce %d planks."), planks))
  end
  if splinters > 0 then
    create_items(pos, item_splinter, splinters)
    tell(MsgType.good, string.format(locale.gettext("You produce %d splinters."), splinters))
  end
  if planks < max_planks_per_log // 2 then tell(MsgType.bad, locale.gettext("You waste a lot of the wood.")) end
  user:resume_multi_activity()
end

return activities
