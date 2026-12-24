-- Turns and ends of the activities that name one of these keys as `on_turn` or `on_finish` in
-- player_activities.jsonc.

require("lua/lib/methods")
local fill = require("lua/examine_common").fill
local route_fuel = require("lua/gas_station").route_fuel

local act_multiple_chop_trees = ActivityTypeId.new("ACT_MULTIPLE_CHOP_TREES")
local act_multiple_fish = ActivityTypeId.new("ACT_MULTIPLE_FISH")
local act_tidy_up = ActivityTypeId.new("ACT_TIDY_UP")
local body_part_mouth = BodyPartTypeId.new("mouth")
local effect_ai_waiting = EffectTypeId.new("ai_waiting")
local effect_sheared = EffectTypeId.new("sheared")
local effect_tied = EffectTypeId.new("tied")
local effect_well_fed = EffectTypeId.new("well_fed")
local field_fire = FieldTypeId.new("fd_fire")
local flag_durable_lockpick = JsonFlagId.new("DURABLE_LOCKPICK")
local flag_fish_good = JsonFlagId.new("FISH_GOOD")
local flag_fish_poor = JsonFlagId.new("FISH_POOR")
local flag_forage_hallu = JsonFlagId.new("FORAGE_HALLU")
local flag_forage_poison = JsonFlagId.new("FORAGE_POISON")
local flag_hidden_hallu = JsonFlagId.new("HIDDEN_HALLU")
local flag_hidden_item = JsonFlagId.new("HIDDEN_ITEM")
local flag_hidden_poison = JsonFlagId.new("HIDDEN_POISON")
local flag_irremovable = JsonFlagId.new("IRREMOVABLE")
local flag_perfect_lockpick = JsonFlagId.new("PERFECT_LOCKPICK")
local item_animal = ItypeId.new("animal")
local item_battery = ItypeId.new("battery")
local item_bone_human = ItypeId.new("bone_human")
local item_electrohack = ItypeId.new("electrohack")
local item_log = ItypeId.new("log")
local item_mind_scan = ItypeId.new("mind_scan_robofac")
local item_muscle = ItypeId.new("muscle")
local item_nail = ItypeId.new("nail")
local item_plank = ItypeId.new("2x4")
local item_splinter = ItypeId.new("splinter")
local item_stick_long = ItypeId.new("stick_long")
local item_wind = ItypeId.new("wind")
local item_wool_staple = ItypeId.new("wool_staple")
local morale_feeling_good = MoraleTypeDataId.new("morale_feeling_good")
local morale_haircut = MoraleTypeDataId.new("morale_haircut")
local morale_play_with_pet = MoraleTypeDataId.new("morale_play_with_pet")
local morale_shave = MoraleTypeDataId.new("morale_shave")
local skill_computer = SkillId.new("computer")
local skill_fabrication = SkillId.new("fabrication")
local skill_firstaid = SkillId.new("firstaid")
local skill_mechanics = SkillId.new("mechanics")
local skill_survival = SkillId.new("survival")
local trait_stocky_troglo = MutationBranchId.new("STOCKY_TROGLO")

local moves_per_second = 100
-- The fatigue at which a character is dead tired.
local fatigue_dead_tired = 383
local max_planks_per_log = 10
-- Turning a crank by hand sustains about 7 watts, which is 1 kJ in this many seconds.
local crank_interval = 144
local max_skill_to_practice = 99
-- The chance to catch a fish in a turn is counted in this many.
local fish_chance_in = 600000

-- An average sheep gives about 10 pounds of wool.
local wool_per_sheep = 22

-- Damage of an item that is worse by one step.
local damage_per_level = 1000

-- Hacking takes this much battery charge or, from a bionic, this many kilojoules.
local hack_charges = 25
local hack_energy = 25

local grave_monsters = {
  "mon_zombie",
  "mon_zombie_fat",
  "mon_zombie_rot",
  "mon_skeleton",
  "mon_zombie_crawler",
}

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

---@param opts { bonus: integer, max: integer }
function Character:enjoy_work(opts)
  self:add_morale(
    morale_feeling_good,
    opts.bonus,
    opts.max,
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
---@param group string
---@return Item[]
function Character:find_forage(group)
  local found = gapi.get_map():create_item_group_at(self:get_pos_ms(), group)
  for _, item in ipairs(found) do
    gapi.add_msg(MsgType.good, string.format(locale.gettext("You found: %s!"), item:tname(1, true, 0)))
  end
  return found
end

function Item:spoil_forage()
  if self:has_flag(flag_forage_poison) and one_in(10) then
    self:set_flag(flag_hidden_poison)
    self.poison = gapi.rng(2, 7)
  end
  if self:has_flag(flag_forage_hallu) and not self:has_flag(flag_hidden_poison) and one_in(10) then
    self:set_flag(flag_hidden_hallu)
  end
end

---Tires the worker. `moves` is the length of the work, the other keys say how many seconds of it cost one point.
---@param opts { moves: integer, kcal: integer, thirst: integer, fatigue: integer, stamina: integer }
function Character:tire(opts)
  local points = function(seconds) return math.max(1, opts.moves // (seconds * moves_per_second)) end
  self:mod_stored_kcal(-points(opts.kcal))
  self:mod_thirst(points(opts.thirst))
  self:mod_fatigue(points(opts.fatigue))
  self:mod_stamina(-points(opts.stamina))
end

---Tires the avatar for digging. The length of the activity already counts strength, terrain and helpers.
---@param params LuaActivityCallbackParams
local tire_digger = function(params)
  if not params.user:is_avatar() then return end
  local moves = params.activity.moves_total
  if params.user:has_trait(trait_stocky_troglo) then moves = moves // 2 end
  params.user:tire({ moves = moves, kcal = 45, thirst = 360, fatigue = 180, stamina = 5 })
end

---Moves of work left for one worker when up to three others help.
---@param moves integer
---@return integer
function Character:moves_with_help(moves) return moves * (10 - #self:get_crafting_helpers(3)) // 10 end

---The tile an activity works on.
---@param params LuaActivityCallbackParams
---@return TripointBubMs
local place_of = function(params) return gapi.abs_to_bub((assert(params.pos, "the activity has no place"))) end

---@param opts { params: LuaActivityCallbackParams, id: string, variant: string, volume: string, clip_volume: string?, clip_percent: integer?, category: string, text: string, interval: TimeDuration? }
local make_noise = function(opts)
  local params = opts.params
  local pos = place_of(params)
  local percent = opts.clip_percent or gapi.get_heard_volume(pos, opts.clip_volume or opts.volume)
  gapi.play_activity_sound(opts.id, opts.variant, percent)
  -- A sound each turn would be too much.
  if not gapi.once_every(opts.interval or TimeDuration.from_minutes(1)) then return end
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
---@param item Item
function Character:mark_result(item) item:set_var_str("activity_var", self.name) end

---@param texts { params: LuaActivityCallbackParams, player: string, npc: string }
local finish_mining = function(texts)
  local params = texts.params
  local user = params.user
  local map = gapi.get_map()
  local pos = place_of(params)
  tire_digger(params)
  params.activity:set_to_null()
  user:add_msg_player_or_npc(MsgType.good, texts.player, texts.npc)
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
      user:mark_result(item)
    end
  end
end

---@param opts { pos: TripointBubMs, id: ItypeId, count: integer }
local create_items = function(opts)
  for _ = 1, opts.count do
    gapi.get_map():create_item_at(opts.pos, opts.id, -1)
  end
end

---Work on many tiles that sent the fisher here ends by tidying up.
function Character:stop_zone_fishing()
  if self:get_backlog_activity() ~= act_multiple_fish then return end
  self:clear_backlog()
  self:assign_activity(act_tidy_up)
end

---Lands a fish as a corpse at the feet of the fisher.
function Character:catch_fish()
  local map = gapi.get_map()
  local pos = self:get_pos_ms()
  local group = monster_groups.get_monsters_from_group(MonsterGroupId.new("GROUP_FISH"))
  local fish = assert(group[gapi.rng(1, #group)], "GROUP_FISH is empty")
  map:create_corpse_at(pos, fish, gapi.current_turn() + TimeDuration.from_turns(gapi.rng(0, 3 * 60 * 60)))
  self:tell({ kind = MsgType.good, text = string.format(locale.gettext("You caught a %s."), fish:obj():nname(1)) })
  for _, item in pairs(map:get_items_at(pos):items()) do
    if item:is_corpse() and not item:has_var("activity_var") then self:mark_result(item) end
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
  local bush = place_of(params)
  -- The forager may have been moved away from the bush.
  if user:get_pos_ms():square_dist(bush) > 1 then return end

  local season = forage_seasons[gapi.current_turn():season_index()]
  local roll = gapi.rng(1, 100)
  map:set_ter_at(bush, TerId.new("t_underbrush_harvested_" .. season):int_id())

  local found_something = false
  -- Survival helps more than perception. Both also shorten the search.
  if roll < user:get_skill_level(skill_survival) * 3 + user:get_per() - 2 then
    for _, item in ipairs(user:find_forage("forage_" .. season)) do
      item:spoil_forage()
      found_something = true
    end
  end
  if one_in(10) and #user:find_forage("trash_forest") > 0 then found_something = true end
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
  params.user:enjoy_work({ bonus = 5, max = 10 })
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
      user:enjoy_work({ bonus = 3, max = 40 })
      if tool:ammo_remaining() == 0 then
        local text = locale.gettext("The %s runs out of batteries.")
        gapi.add_msg(MsgType.info, string.format(text, tool:tname(1, true, 0)))
      end
    else
      user:enjoy_work({ bonus = 1, max = 40 })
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
  params.user:enjoy_work({ bonus = 10, max = 40 })
end

---@param params LuaActivityCallbackParams
activities.CLEAR_RUBBLE_FINISH = function(params)
  local map = gapi.get_map()
  local pos = place_of(params)
  local rubble = map:get_furn_at(pos):obj()
  if params.user:is_avatar() then
    gapi.add_msg(MsgType.info, string.format(locale.gettext("You clear up the %s."), rubble:name()))
  end
  map:create_item_group_at(pos, rubble:bash_drop_group())
  map:set_furn_at(pos, FurnId.new("f_null"):int_id())
end

---@param params LuaActivityCallbackParams
activities.BURROW_TURN = function(params)
  make_noise({
    params = params,
    id = "activity",
    variant = "burrow",
    volume = "65 dB",
    clip_volume = "70 dB",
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
  gapi.get_map():destroy(place_of(params), true)
end

---@param params LuaActivityCallbackParams
activities.PICKAXE_TURN = function(params)
  make_noise({
    params = params,
    id = "tool",
    variant = "pickaxe",
    volume = "90 dB",
    clip_volume = "80 dB",
    category = "destructive_activity",
    --~ Sound of a Pickaxe at work!
    text = locale.gettext("CHNK!  CHNK!  CHNK!"),
  })
end

---@param params LuaActivityCallbackParams
activities.PICKAXE_FINISH = function(params)
  finish_mining({ params = params, player = locale.gettext("You finish digging."), npc = locale.gettext("<npcname> finishes digging.") })
end

---@param params LuaActivityCallbackParams
activities.JACKHAMMER_TURN = function(params)
  make_noise({
    params = params,
    id = "tool",
    variant = "jackhammer",
    volume = "130 dB",
    category = "destructive_activity",
    --~ Sound of a jackhammer at work!
    text = locale.gettext("TATATATATATATAT!"),
  })
end

---@param params LuaActivityCallbackParams
activities.JACKHAMMER_FINISH = function(params)
  finish_mining({ params = params, player = locale.gettext("You finish drilling."), npc = locale.gettext("<npcname> finishes drilling.") })
end

---@param params LuaActivityCallbackParams
activities.CHURN_FINISH = function(params)
  if params.user:is_avatar() then gapi.add_msg(locale.gettext("You finish churning up the earth here.")) end
  gapi.get_map():set_ter_at(place_of(params), TerId.new("t_dirtmound"):int_id())
  params.user:resume_multi_activity()
end

---@param params LuaActivityCallbackParams
activities.FILL_PIT_TURN = function(params)
  make_noise({
    params = params,
    id = "tool",
    variant = "shovel",
    volume = "60 dB",
    clip_percent = 100,
    category = "activity",
    --~ Sound of a shovel filling a pit or mound at work!
    text = locale.gettext("hsh!"),
  })
end

---@param params LuaActivityCallbackParams
activities.FILL_PIT_FINISH = function(params)
  local map = gapi.get_map()
  local pos = place_of(params)
  local pit = map:get_ter_at(pos):obj()
  map:set_ter_at(pos, pit.fill_result:int_id())
  params.user:tire({
    moves = params.user:moves_with_help(pit.fill_minutes * 60 * moves_per_second),
    kcal = 20,
    thirst = 180,
    fatigue = 90,
    stamina = 15,
  })
  if params.user:is_avatar() then
    gapi.add_msg(MsgType.good, string.format(locale.gettext("You finish filling up %s."), pit:name()))
  end
end

---@param params LuaActivityCallbackParams
activities.PRY_NAILS_TURN =
  function(params) gapi.play_activity_sound("tool", "hammer", gapi.get_heard_volume(place_of(params), "70 dB")) end

---@param params LuaActivityCallbackParams
activities.PRY_NAILS_FINISH = function(params)
  local user = params.user
  local map = gapi.get_map()
  local pos = place_of(params)
  local boards = map:get_ter_at(pos):obj()
  if user:is_avatar() then gapi.add_msg(locale.gettext("You pry out the nails from the terrain.")) end
  user:practice(skill_fabrication, 1, 1, false)
  local nails, planks = table.unpack(boards:nail_pull_items())
  map:create_item_at(user:get_pos_ms(), item_nail, assert(nails))
  create_items({ pos = user:get_pos_ms(), id = item_plank, count = assert(planks) })
  map:set_ter_at(pos, boards.nail_pull_result:int_id())
end

---@param params LuaActivityCallbackParams
activities.CHOP_TURN = function(params)
  make_noise({
    params = params,
    id = "tool",
    variant = "axe",
    volume = "85 dB",
    category = "activity",
    --~ Sound of a wood chopping tool at work!
    text = locale.gettext("CHK!"),
  })
end

---@param params LuaActivityCallbackParams
activities.CHOP_LOGS_FINISH = function(params)
  local user = params.user
  local map = gapi.get_map()
  local pos = place_of(params)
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
      user:mark_result(item)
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
  user:tire({ moves = user:moves_with_help(user:chop_moves(tool)), kcal = 80, thirst = 720, fatigue = 360, stamina = 10 })
  user:resume_multi_activity()
end

---@param params LuaActivityCallbackParams
activities.CHOP_PLANKS_FINISH = function(params)
  local user = params.user
  local pos = place_of(params)
  local tell = function(...)
    if user:is_avatar() then gapi.add_msg(...) end
  end
  -- Fabrication gives more planks from a log.
  local rolled = math.modf(gapi.normal_roll(2 + user:get_skill_level(skill_fabrication), 1))
  local planks = assert(math.tointeger(rolled))
  local wasted = max_planks_per_log - planks
  local splinters = gapi.rng(wasted, wasted * 3)
  planks = math.min(planks, max_planks_per_log)
  if planks > 0 then
    create_items({ pos = pos, id = item_plank, count = planks })
    tell(MsgType.good, string.format(locale.gettext("You produce %d planks."), planks))
  end
  if splinters > 0 then
    create_items({ pos = pos, id = item_splinter, count = splinters })
    tell(MsgType.good, string.format(locale.gettext("You produce %d splinters."), splinters))
  end
  if planks < max_planks_per_log // 2 then tell(MsgType.bad, locale.gettext("You waste a lot of the wood.")) end
  user:resume_multi_activity()
end

---@param params LuaActivityCallbackParams
activities.WAIT_STAMINA_TURN = function(params)
  local user = params.user
  local values = params.activity.values
  local target = values[1] or user:get_stamina_max()
  -- The end compares with the stamina at the start.
  if #values == 1 then params.activity.values = { target, user:get_stamina() } end
  if user:get_stamina() < target then return end
  activities.WAIT_STAMINA_FINISH(params)
  params.activity:set_to_null()
end

---@param params LuaActivityCallbackParams
activities.WAIT_STAMINA_FINISH = function(params)
  local user = params.user
  local stamina = user:get_stamina()
  local target, initial = table.unpack(params.activity.values)
  if target then
    if stamina < target and stamina <= (initial or stamina) then
      gdebug.log_error(string.format("waited for %d stamina, but it stays at %d", target, stamina))
    end
  elseif not user:is_avatar() then
    return
  elseif stamina < user:get_stamina_max() then
    gapi.add_msg(locale.gettext("You are bored of waiting, so you stop."))
  else
    gapi.add_msg(locale.gettext("You finish waiting and feel refreshed."))
  end
end

---@param params LuaActivityCallbackParams
activities.HOTWIRE_CAR_FINISH = function(params)
  local x, y, skill = table.unpack(params.activity.values)
  local pos = gapi.abs_to_bub(TripointAbsMs.new(assert(x), assert(y), params.user:get_pos_ms().z))
  local vehicle = gapi.get_map():get_vehicle_at(pos)
  if not vehicle then
    gdebug.log_error("hotwiring: the vehicle is gone")
    return
  end
  if skill > gapi.rng(1, 6) then
    vehicle:set_locked(false)
    gapi.add_msg(locale.gettext("This wire will start the engine."))
  elseif skill > gapi.rng(0, 4) then
    vehicle:set_locked(false)
    vehicle:set_alarm_on(vehicle:has_security_working())
    gapi.add_msg(locale.gettext("This wire will probably start the engine."))
  elseif vehicle:is_alarm_on() then
    vehicle:set_locked(false)
    gapi.add_msg(locale.gettext("By process of elimination, this wire will start the engine."))
  else
    vehicle:set_alarm_on(vehicle:has_security_working())
    gapi.add_msg(locale.gettext("The red wire always starts the engine, doesn't it?"))
  end
end

---@param params LuaActivityCallbackParams
activities.MAKE_ZLAVE_FINISH = function(params)
  local user = params.user
  local body ---@type Item?
  for _, item in pairs(gapi.get_map():get_items_at(user:get_pos_ms()):items()) do
    if item:display_name(1) == params.activity.str_values[1] then body = item end
  end
  if not body then
    gapi.add_msg(MsgType.info, locale.gettext("There's no corpse to make into a zombie slave!"))
    return
  end

  ---@param gain { min: integer, max: integer }
  local practice = function(gain)
    for _, skill in ipairs({ skill_firstaid, skill_survival }) do
      user:practice(skill, gapi.rng(gain.min, gain.max), max_skill_to_practice, false)
    end
  end
  local tell = function(type, text)
    if user:is_avatar() then gapi.add_msg(type, text) end
  end
  local success = params.activity.values[1] or 0
  if success > 0 then
    practice({ min = 2, max = 5 })
    tell(
      MsgType.good,
      locale.gettext(
        "You slice muscles and tendons, and remove body parts until you're confident the zombie won't be able to attack you when it reanimates."
      )
    )
    -- The corpse may still regenerate in another way than planned.
    body:set_var_str("zlave", one_in(10) and "mutilated" or "zlave")
  elseif success > -20 then
    practice({ min = 3, max = 6 })
    tell(
      MsgType.warning,
      locale.gettext(
        "You hack into the corpse and chop off some body parts.  You think the zombie won't be able to attack when it reanimates."
      )
    )
    success = success + gapi.rng(1, 20)
    body:set_var_str("zlave", success > 0 and not one_in(5) and "zlave" or "mutilated")
  else
    practice({ min = 1, max = 8 })
    body:mod_damage(gapi.rng(0, body:get_max_damage() - body:get_damage()), DamageType.DT_STAB)
    if body:get_damage() == body:get_max_damage() then
      body:deactivate()
      tell(MsgType.warning, locale.gettext("You cut up the corpse too much, it is thoroughly pulped."))
    else
      tell(
        MsgType.warning,
        locale.gettext(
          "You cut into the corpse trying to make it unable to attack, but you don't think you have it right."
        )
      )
    end
  end
end

---The tool stores the interval in turns, the charges and the fatigue as values, and the ammo and two texts as
---str_values.
---@param params LuaActivityCallbackParams
activities.HAND_CRANK_TURN = function(params)
  local user = params.user
  local tool = params.activity.tools[1]
  if not tool then
    gdebug.log_error("cranking: the tool is gone")
    params.activity.moves_left = 0
    return
  end
  local interval, charges, fatigue = table.unpack(params.activity.values)
  local ammo, full_text, tired_text = table.unpack(params.activity.str_values)
  local stop = function(text, default)
    params.activity.moves_left = 0
    gapi.add_msg(MsgType.info, locale.gettext(text and text ~= "" and text or default))
  end
  if not interval or interval <= 0 then interval = crank_interval end

  if gapi.once_every(TimeDuration.from_turns(interval)) then
    fatigue = math.max(0, fatigue or 1)
    user:mod_fatigue(fatigue)
    user:mod_stamina(-fatigue * 36)
    if tool:ammo_capacity(false) > tool:ammo_remaining() then
      local ammo_type = ammo and ammo ~= "" and ItypeId.new(ammo) or item_battery
      tool:add_charges(math.max(1, charges or 1), ammo_type)
    end
    if tool:ammo_remaining() >= tool:ammo_capacity(false) then
      stop(full_text, "You've charged the battery completely.")
    end
  end
  if user:get_fatigue() >= fatigue_dead_tired then stop(tired_text, "You're too exhausted to keep cranking.") end
end

---@param params LuaActivityCallbackParams
activities.MIND_SPLICER_FINISH = function(params)
  local card = params.activity.targets[1]
  if not card then
    gdebug.log_error("mind splicing: the data card is gone")
    return
  end
  if params.user:is_avatar() then
    gapi.add_msg(MsgType.info, locale.gettext("…you finally find the memory banks."))
    gapi.add_msg(MsgType.info, locale.gettext("The kit makes a copy of the data inside the bionic."))
  end
  card:clear_items()
  card:add_item_with_id(item_mind_scan, -1)
end

---@param params LuaActivityCallbackParams
activities.TOOLMOD_ADD_FINISH = function(params)
  local tool = params.activity.tools[1]
  local mod = params.activity.targets[1]
  if not tool or not mod then
    gdebug.log_error("attaching a mod: the tool or the mod is gone")
    return
  end
  if params.user:is_avatar() then
    local text = locale.gettext("You successfully attached the %1$s to your %2$s.")
    gapi.add_msg(MsgType.good, fill(text, mod:tname(1, true, 0), tool:tname(1, true, 0)))
  end
  mod:set_flag(flag_irremovable)
  tool:put_in(mod)
end

---@param params LuaActivityCallbackParams
activities.PLANT_SEED_FINISH = function(params)
  local user = params.user
  local map = gapi.get_map()
  local pos = place_of(params)
  local id = ItypeId.new((assert(params.activity.str_values[1], "planting: no seed")))
  local seed_type = id:obj()
  local seed = user:use_one(id)
  if seed then
    seed:set_age(TimeDuration.from_turns(0))
    seed:erase_var("activity_var")
    seed:set_flag(flag_hidden_item)
    map:add_item(pos, seed)
    local flag = seed_type:slot_seed().required_terrain_flag
    local planter = map:has_furn_flag_at(flag, pos)
    local planted = planter and map:get_furn_at(pos):obj():plant_transform() or FurnId.new("f_plant_seed")
    map:set_furn_at(pos, planted:int_id())
    -- Seeds for open ground turn the soil back to dirt.
    if not planter and flag == "PLANTABLE" then map:set_ter_at(pos, TerId.new("t_dirt"):int_id()) end
    local name = seed_type:get_name(1)
    user:add_msg_player_or_npc(
      MsgType.neutral,
      string.format(locale.gettext("You plant some %s."), name),
      string.format(locale.gettext("<npcname> plants some %s."), name)
    )
  end
  params.activity:set_to_null()
  user:resume_multi_activity()
end

---@param params LuaActivityCallbackParams
activities.FISH_TURN = function(params)
  local user = params.user
  local spot = gapi.good_fishing_spot(gapi.abs_to_bub(params.activity.placement))
  if spot == 0 or user:is_blind() then
    params.activity:set_to_null()
    user:tell({ kind = MsgType.info, text = locale.gettext("You realize fishing here at the moment is pointless, and stop.") })
    user:stop_zone_fishing()
    return
  end
  local rod = params.activity.tools[1]
  if not rod then
    gdebug.log_error("fishing: the rod is gone")
    params.activity:set_to_null()
    return
  end
  local skill = user:get_skill_level(skill_survival)
  if rod:has_flag(flag_fish_poor) then
    skill = skill + gapi.rng(1, 8)
  elseif rod:has_flag(flag_fish_good) then
    for _ = 1, 3 do
      skill = skill + gapi.rng(1, 6)
    end
  end
  -- Skill and rod limit the catch, however many fish there are.
  if gapi.x_in_y(math.min(skill * 20, 1 + skill * spot), fish_chance_in) then
    user:tell({ kind = MsgType.good, text = locale.gettext("You feel a tug on your line!") })
    user:catch_fish()
  end
  if gapi.once_every(TimeDuration.from_minutes(60)) then
    user:practice(skill_survival, gapi.rng(1, 3), max_skill_to_practice, false)
  end
end

---@param params LuaActivityCallbackParams
activities.FISH_FINISH = function(params)
  params.activity:set_to_null()
  params.user:tell({ kind = MsgType.info, text = locale.gettext("You finish fishing") })
  params.user:stop_zone_fishing()
end

---@param params LuaActivityCallbackParams
activities.CHOP_TREE_FINISH = function(params)
  local user = params.user
  local map = gapi.get_map()
  local pos = place_of(params)
  local direction = TripointRelMs.new(0, 0, 0) ---@type TripointRelMs?
  if not user:is_npc() then
    if user:get_backlog_activity() ~= act_multiple_chop_trees then
      repeat
        direction = gapi.choose_direction(locale.gettext("Select a direction for the tree to fall in."))
      until direction
    end
  elseif not gapi.get_creature_at(pos) and not map:get_vehicle_at(pos) then
    -- An NPC lets the tree fall to any of the nine tiles around it.
    local i = gapi.rng(0, 8)
    direction = TripointRelMs.new(i % 3 - 1, i // 3 - 1, 0)
  end

  local to_x = gapi.rng(-1, 1)
  local to_y = gapi.rng(-1, 1)
  direction = assert(direction)
  local to = pos + TripointRelMs.new(3 * direction.x + to_x, 3 * direction.y + to_y, 0)
  local trunk = TerId.new("t_trunk"):int_id()
  for _, p in ipairs(gapi.line_to(pos, to, gapi.rng(1, 8))) do
    map:batter(p, 300, 5)
    map:set_ter_at(p, trunk)
  end
  map:set_ter_at(pos, TerId.new("t_stump"):int_id())
  local done = locale.gettext("You finish chopping down a tree.")
  user:tell({ kind = MsgType.good, text = done })
  map:collapse_at(pos)
  gapi.play_variant_sound("misc", "timber", gapi.get_heard_volume(pos, "95 dB"), false)
  params.activity:set_to_null()

  local tool = params.activity.tools[1]
  if not tool then
    gdebug.log_error("chopping a tree: the tool is gone")
    return
  end
  local moves = user:chop_moves(tool)
  user:tell({ kind = MsgType.good, text = done })
  user:tire({ moves = user:moves_with_help(moves), kcal = 80, thirst = 720, fatigue = 360, stamina = 10 })
  user:resume_multi_activity()
end

---@param params LuaActivityCallbackParams
activities.START_ENGINES_FINISH = function(params)
  params.activity:set_to_null()
  local vehicle = gapi.get_remote_vehicle() or (params.pos and gapi.get_map():get_vehicle_at(place_of(params)))
  if not vehicle then return end

  local attempted, fuelled_attempted, started, fuelled_started, other_started = 0, 0, 0, 0, 0
  for e = 0, vehicle:engine_count() - 1 do
    if vehicle:is_engine_on(e) then
      local fuelled = not vehicle:is_engine_type(e, item_muscle)
        and not vehicle:is_engine_type(e, item_animal)
        and not vehicle:is_engine_type(e, item_wind)
      attempted = attempted + 1
      if fuelled then fuelled_attempted = fuelled_attempted + 1 end
      if vehicle:start_engine(e) then
        started = started + 1
        if fuelled then
          fuelled_started = fuelled_started + 1
        else
          other_started = other_started + 1
        end
      end
    end
  end
  vehicle:set_engine_on(started > 0)

  local say = function(text) gapi.add_msg(string.format(text, vehicle:name())) end
  if attempted == 0 then
    gapi.add_msg(MsgType.info, string.format(locale.gettext("The %s doesn't have an engine!"), vehicle:name()))
  elseif fuelled_attempted == 0 then
    -- Nothing with fuel was switched on.
  elseif fuelled_attempted == fuelled_started then
    say(locale.vgettext("The %s's engine starts up.", "The %s's engines start up.", fuelled_started))
  elseif fuelled_started > 0 then
    say(locale.vgettext("One of the %s's engines start up.", "Some of the %s's engines start up.", fuelled_started))
  elseif other_started > 0 then
    say(locale.gettext("The %s is ready for movement."))
  else
    local text =
      locale.vgettext("The %s's engine fails to start.", "The %s's engines fail to start.", fuelled_attempted)
    gapi.add_msg(MsgType.bad, string.format(text, vehicle:name()))
  end

  if params.activity.values[1] ~= 0 and started == 0 and not vehicle:is_moving() then
    params.user:set_controlling_vehicle(false)
    gapi.add_msg(locale.gettext("You let go of the controls."))
  end
end

---`name` is the skill, martial art or spell that the teacher sells.
---@param params LuaActivityCallbackParams
activities.TRAIN_FINISH = function(params)
  local user = params.user
  local name = params.activity.name
  local skill = SkillId.new(name)
  local style = MartialArtsId.new(name)
  local spell = SpellTypeId.new(name)
  if skill:is_valid() then
    local old = user:get_skill_level(skill)
    user:get_skill_level_object(skill):train(100 * (old + 1), true)
    local new = user:get_skill_level(skill)
    if old ~= new then
      local text = locale.gettext("You finish training %s to level %d.")
      gapi.add_msg(MsgType.good, string.format(text, skill:obj():name(), new))
      gapi.send_event("gains_skill_level", { character = user, skill = name, new_level = new })
    else
      gapi.add_msg(MsgType.good, string.format(locale.gettext("You get some training in %s."), skill:obj():name()))
    end
  elseif style:is_valid() then
    gapi.send_event("learns_martial_art", { character = user, martial_art = name })
    user:learn_style(style)
  elseif not spell:is_valid() then
    gdebug.log_error("training finished without a valid skill, style or spell name")
  elseif gapi.get_avatar():get_magic():knows_spell(spell) then
    local studying = user:get_magic():get_spell(spell)
    -- The game counts the experience with single precision before rounding it.
    local xp = string.unpack("f", string.pack("f", studying:exp_modifier(user) * (params.activity.values[1] or 0)))
    local whole, rest = math.modf(xp)
    if rest > 0 and gapi.x_in_y(rest, 1) then whole = whole + 1 end
    studying:gain_exp(assert(math.tointeger(whole)))
    user:tell({ kind = MsgType.good, text = string.format(locale.gettext("You learn a little about the spell: %s"), studying:name()) })
  else
    user:get_magic():learn_spell(spell, user)
    -- The player may decline, since a spell can lock out other magic.
    if user:get_magic():knows_spell(spell) then
      gapi.add_msg(
        MsgType.good,
        string.format(locale.gettext("You learn %s."), user:get_magic():get_spell(spell):name())
      )
    end
  end
end

---@param params LuaActivityCallbackParams
activities.TRAIN_PET_FINISH = function(params)
  local user = params.user
  local pet = params.activity.monsters[1]
  if not pet then return end
  local name = params.activity.str_values[1]
  local training = pet:get_pet_training()
  if training and user:get_skill_level(training.skill) < training.min_skill then
    user:tell({ kind = MsgType.bad, text = string.format(locale.gettext("You lack the skill to train %s effectively."), name) })
    return
  end
  pet:remove_effect(effect_well_fed)
  pet:remove_effect(effect_ai_waiting)
  local rating = 10 * user:get_skill_level(training and training.skill or skill_survival)
  if pet:is_bonded_to(user) then rating = rating * 2 end
  if rating < 100 and rating < gapi.rng(0, 100) then
    local text = locale.gettext("Training your %s takes time, but they haven't learned anything new yet.")
    user:tell({ kind = MsgType.neutral, text = string.format(text, name) })
  elseif training then
    pet:set_training_level(math.min(pet.training_level + 1, training.max_level))
    local text = locale.gettext("Training your %s has paid off!  They are now at training level %d/%d.")
    user:tell({ kind = MsgType.good, text = string.format(text, name, pet.training_level, training.max_level) })
  end
  params.activity:set_to_null()
  pet:on_pet_bonding(user)
end

---The character stores what the training item teaches when the training starts.
---@param params LuaActivityCallbackParams
activities.TRAIN_SKILL_TURN = function(params)
  local user = params.user
  local activity = params.activity
  local stop = function(text)
    activity.moves_left = 0
    if text then gapi.add_msg(MsgType.info, text) end
  end
  local fail = function(text)
    gdebug.log_error(text)
    stop()
  end
  local tool = activity:get_power_tool()
  if not tool then return fail("training: the tool is gone") end
  local charges = tool.charges
  local number = function(key) return math.tointeger(tonumber(user:get_value(key))) or 0 end
  local interval = number("training_iuse_skill_interval")
  if interval <= 0 then return fail("training_iuse_skill_interval is invalid") end

  if gapi.once_every(TimeDuration.from_minutes(interval)) then
    local name = user:get_value("training_iuse_skill")
    if name == "" then return fail("training_iuse_skill is empty") end
    local skill = SkillId.new(name)
    local max_level = number("training_iuse_skill_xp_max_level")
    local fatigue = number("training_iuse_skill_fatigue")
    user:mod_fatigue(fatigue)
    user:mod_stamina(-fatigue * 36)
    if tool:ammo_remaining() > 0 then
      tool:ammo_consume(1, user:get_pos_ms())
      activity:drain_power_source(tool, charges)
    elseif tool:ammo_required() > 0 then
      return stop(string.format(locale.gettext("The %s runs out of power."), tool:tname(1, true, 0)))
    end
    if user:get_skill_level(skill) >= max_level then
      return stop(locale.gettext("You can no longer learn anything from this."))
    end
    if gapi.rng(1, 100) < number("training_iuse_skill_xp_chance") then
      user:practice(skill, number("training_iuse_skill_xp"), max_level, false)
    end
  end

  if user:get_fatigue() >= fatigue_dead_tired then
    activity:drain_power_source(tool, charges)
    stop(locale.gettext("You're too tired to continue."))
  end
end

---@param params LuaActivityCallbackParams
activities.TRAIN_SKILL_FINISH = function(params)
  if params.user:is_avatar() then
    gapi.add_msg(MsgType.good, locale.gettext("You feel like you've learned a little bit."))
  end
end

---Takes the charges of one turn of work from the tool. Without enough of them the work stops.
---@param params LuaActivityCallbackParams
---@return boolean
local use_tool = function(params)
  local user = params.user
  local tool = params.activity.tools[1]
  if not tool then
    gdebug.log_warn(params.activity:id_str() .. ": the tool is gone")
    params.activity:set_to_null()
    return false
  end
  if tool:ammo_sufficient() then
    tool:ammo_consume(tool:ammo_required(), tool:bub_pos())
    return true
  end
  local name = tool:tname(1, true, 0)
  if user:is_avatar() then
    gapi.add_msg(MsgType.bad, fill(locale.gettext("Your %1$s ran out of charges."), name))
  elseif gapi.get_avatar():sees(user:get_pos_ms()) then
    gapi.add_msg(fill(locale.gettext("%1$s %2$s ran out of charges."), user:disp_name(false, true), name))
  end
  user:cancel_activity()
  return false
end

---Turns the tile into what the tool leaves of it. Returns nil if the tool cannot cut what is there now.
---@param pos TripointBubMs
---@param kind "hacksaw"|"boltcut"|"oxytorch"
---@return table?
local cut_tile = function(pos, kind)
  local map = gapi.get_map()
  local furn = map:get_furn_at(pos):obj()
  local has_furn = furn:str_id():str() ~= "f_null"
  local ter = map:get_ter_at(pos):obj()
  local data
  if has_furn then
    data = furn:get_cut_data(kind)
  else
    data = ter:get_cut_data(kind)
  end
  if not data or not data.result:is_valid() then
    local name = has_furn and furn:str_id():str() or ter:str_id():str()
    gdebug.log_warn(string.format("%s: cannot cut %s", kind, name))
    return nil
  end
  if has_furn then
    map:set_furn_at(pos, data.result:int_id())
  else
    map:set_ter_at(pos, data.result:int_id())
  end
  return data
end

---Drops what is left of a cut tile. `on_reject` gets the items that find no room there.
---@param opts { pos: TripointBubMs, byproducts: table[], on_reject: fun(item: Item)? }
local drop_byproducts = function(opts)
  ---@param left { id: ItypeId, charges: integer }
  local drop = function(left)
    local rest = gapi.get_map():add_item(opts.pos, gapi.create_item(left.id, left.charges))
    if rest and opts.on_reject then opts.on_reject(rest) end
  end
  for _, byproduct in ipairs(opts.byproducts) do
    local amount = byproduct.count + gapi.rng(byproduct.random_min, byproduct.random_max)
    if byproduct.item:obj():is_stackable() then
      drop({ id = byproduct.item, charges = amount })
    else
      for _ = 1, amount do
        drop({ id = byproduct.item, charges = -1 })
      end
    end
  end
end

---@param data table
function Character:tell_cut(data)
  if data.message ~= "" then self:tell({ kind = MsgType.info, text = data.message }) end
end

---@param params LuaActivityCallbackParams
activities.HACKSAW_TURN = function(params)
  if params.activity.moves_left <= 0 or not use_tool(params) then return end
  make_noise({
    params = params,
    id = "tool",
    variant = "hacksaw",
    volume = "80 dB",
    category = "destructive_activity",
    --~ Sound of a metal sawing tool at work!
    text = locale.gettext("grnd grnd grnd"),
  })
end

---@param params LuaActivityCallbackParams
activities.HACKSAW_FINISH = function(params)
  local pos = place_of(params)
  local data = cut_tile(pos, "hacksaw")
  if not data then return end
  drop_byproducts({ pos = pos, byproducts = data.byproducts })
  params.user:tell_cut(data)
end

---@param params LuaActivityCallbackParams
activities.BOLTCUT_TURN = function(params)
  if params.activity.moves_left > 0 then use_tool(params) end
end

---@param params LuaActivityCallbackParams
activities.BOLTCUT_FINISH = function(params)
  local pos = place_of(params)
  local data = cut_tile(pos, "boltcut")
  if not data then return end
  gapi.sound({
    pos = pos,
    volume = "60 dB",
    category = "combat",
    text = data.sound ~= "" and data.sound or locale.gettext("Snick, snick, gachunk!"),
    id = "tool",
    variant = "boltcutters",
    source = params.user,
  })
  drop_byproducts({ pos = pos, byproducts = data.byproducts })
  params.user:tell_cut(data)
end

---@param params LuaActivityCallbackParams
activities.OXYTORCH_TURN = function(params)
  if not use_tool(params) then return end
  make_noise({
    params = params,
    id = "tool",
    variant = "oxytorch",
    volume = "65 dB",
    category = "destructive_activity",
    text = locale.gettext("hissssssssss!"),
    interval = TimeDuration.from_turns(2),
  })
end

---@param params LuaActivityCallbackParams
activities.OXYTORCH_FINISH = function(params)
  local map = gapi.get_map()
  local pos = place_of(params)
  local data = cut_tile(pos, "oxytorch")
  if not data then return end
  -- A cut wall can reject items with no free tile nearby. The rest lands at the feet of the worker.
  drop_byproducts({
    pos = pos,
    byproducts = data.byproducts,
    on_reject = function(item) map:add_item_unchecked(params.user:get_pos_ms(), item) end,
  })
  if one_in(2) and map:has_flammable_items_at(pos) then
    map:add_field_at(pos, field_fire:int_id(), 1, TimeDuration.from_minutes(10))
  end
  params.user:tell_cut(data)
end

---The dug tile and the tile for the spoil.
---@param params LuaActivityCallbackParams
---@return TripointBubMs, TripointBubMs
local dug_places = function(params)
  local pos, deposit = table.unpack(params.activity.coords)
  return gapi.abs_to_bub(assert(pos)), gapi.abs_to_bub(assert(deposit))
end

---Leaves the dug terrain and its spoil, and tires the digger. The dug tile and the tile for the spoil are
---coords, the new terrain and the item group of the spoil str_values.
---@param params LuaActivityCallbackParams
---@return string name of the new terrain
local finish_digging = function(params)
  local map = gapi.get_map()
  local pos, deposit = dug_places(params)
  local result, spoil = table.unpack(params.activity.str_values)
  map:set_ter_at(pos, TerId.new(assert(result)):int_id())
  map:create_item_group_at(deposit, assert(spoil))
  params.user:tire({ moves = params.activity.moves_total, kcal = 80, thirst = 720, fatigue = 360, stamina = 10 })
  return map:get_ter_at(pos):obj():name()
end

---@param params LuaActivityCallbackParams
---@param volume string
local dig_noise = function(params, volume)
  if params.activity.moves_left <= 0 then return end
  make_noise({
    params = params,
    id = "tool",
    variant = "shovel",
    volume = volume,
    category = "activity",
    --~ Sound of a shovel digging a pit at work!
    text = locale.gettext("hsh!"),
  })
end

---Opens the coffin of a grave: bones, or something that crawls out of it.
---@param opts { pos: TripointBubMs, deposit: TripointBubMs }
function Character:exhume(opts)
  local pos = opts.pos
  local map = gapi.get_map()
  local coffin = "f_coffin_c"
  if one_in(10) then
    local id = assert(grave_monsters[gapi.rng(1, #grave_monsters)])
    gapi.place_critter_around(MonsterTypeId.new(id), opts.deposit, 0)
    coffin = "f_coffin_o"
    self:tell({ kind = MsgType.warning, text = locale.gettext("Something crawls out of the coffin!") })
  else
    create_items({ pos = pos, id = item_bone_human, count = gapi.rng(5, 15) })
  end
  map:set_furn_at(pos, FurnId.new(coffin):int_id())
  for _, loot in ipairs({ { "allclothes", 50 }, { "grave", 25 }, { "jewelry_front", 20 } }) do
    map:scatter_item_group({ pos = pos, group = loot[1], chance = loot[2] })
  end
  gapi.send_event("exhumes_grave", { character = self })
end

---@param params LuaActivityCallbackParams
activities.DIG_TURN = function(params) dig_noise(params, "60 dB") end

---@param params LuaActivityCallbackParams
activities.DIG_FINISH = function(params)
  local pos, deposit = dug_places(params)
  local grave = gapi.get_map():get_ter_at(pos):str_id():str() == "t_grave"
  if grave then params.user:exhume({ pos = pos, deposit = deposit }) end
  local name = finish_digging(params)
  params.user:tell({ kind = MsgType.good, text = grave and locale.gettext("You finish exhuming a grave.")
      or string.format(locale.gettext("You finish digging the %s."), name) })
end

---@param params LuaActivityCallbackParams
activities.DIG_CHANNEL_TURN = function(params) dig_noise(params, "70 dB") end

---@param params LuaActivityCallbackParams
activities.DIG_CHANNEL_FINISH = function(params)
  local name = finish_digging(params)
  params.user:tell({ kind = MsgType.good, text = string.format(locale.gettext("You finish digging up %s."), name) })
end

---@param params LuaActivityCallbackParams
activities.TOGGLE_GATE_FINISH = function(params) gapi.toggle_gate(place_of(params)) end

---Sounds an alarm at the feet of the user.
---@param opts { volume: string, category: "alarm"|"music" }
function Character:sound_alarm(opts)
  gapi.sound({
    pos = self:get_pos_ms(),
    volume = opts.volume,
    category = opts.category,
    text = locale.gettext("an alarm sound!"),
    id = "environment",
    variant = "alarm",
  })
end

---Sends the police to the user in half an hour, unless they are on their way.
function Character:call_police()
  gapi.add_timed_event({
    type = "wanted",
    delay = TimeDuration.from_minutes(30),
    pos = self:abs_pos():to_sm(),
    once = true,
  })
end

---The lock on a tile: what is in the way of it, how to open it and what the player reads then. Nil if
---there is none to pick.
---@param pos TripointBubMs
---@return { open: fun(), message: string, vehicle: WrappedVehicle? }?
local find_lock = function(pos)
  local map = gapi.get_map()
  local furn = map:get_furn_at(pos):obj()
  local has_furn = furn:str_id():str() ~= "f_null"
  local vehicle = map:get_vehicle_at(pos)
  local text = locale.gettext("The lock opens…")
  if vehicle and not has_furn then
    if not map:has_vehicle_part_with_feature_at(pos, "DOOR_LOCKING", true) then return nil end
    return { open = function() map:unlock_vehicle_door_at(pos) end, message = text, vehicle = vehicle }
  end
  local ter = map:get_ter_at(pos):obj()
  local open, message
  if has_furn then
    if furn.lockpick_result:is_null() then return nil end
    open = function() map:set_furn_at(pos, furn.lockpick_result:int_id()) end
    message = furn:lockpick_message()
  else
    if ter.lockpick_result:is_null() then return nil end
    open = function() map:set_ter_at(pos, ter.lockpick_result:int_id()) end
    message = ter:lockpick_message()
  end
  return {
    open = open,
    message = message ~= "" and message or text,
    vehicle = vehicle,
  }
end

---Picks a lock with the tool, or with the type of tool in str_values, which stands for a bionic.
---@param params LuaActivityCallbackParams
activities.LOCKPICK_FINISH = function(params)
  local user = params.user
  local map = gapi.get_map()
  local pos = place_of(params)
  local tool = params.activity.tools[1]
  local bionic_tool = params.activity.str_values[1] or ""
  local pick = tool
  if not pick and bionic_tool ~= "" and bionic_tool ~= "null" then
    pick = gapi.create_item(ItypeId.new(bionic_tool), -1)
  end
  if not pick then return gdebug.log_warn("picking a lock: the tool is gone") end
  local lock = find_lock(pos)
  if not lock then return gdebug.log_warn("picking a lock: there is none") end

  local perfect = pick:has_flag(flag_perfect_lockpick)
  local skill = user:get_skill_level(skill_mechanics)
  local quality = pick:get_quality("LOCKPICK") - pick:get_damage() / 2000
  local pick_roll = math.floor(math.max(0, 5 * (1.3 ^ skill + quality) + user.dex_cur / 4))
  local lock_roll = gapi.rng(1, 120)
  local practice = 0 ---@type number
  local destroyed = false
  if perfect or pick_roll >= lock_roll then
    practice = lock_roll
    lock.open()
    user:tell({ kind = MsgType.good, text = lock.message })
  elseif lock_roll > 1.5 * pick_roll and not pick:has_flag(flag_durable_lockpick) then
    destroyed = pick:mod_damage(damage_per_level)
    user:tell({ kind = MsgType.bad, text = destroyed and locale.gettext("The lock stumps your efforts to pick it, and you destroy your tool.")
        or locale.gettext("The lock stumps your efforts to pick it, and you damage your tool.") })
  else
    user:tell({ kind = MsgType.bad, text = locale.gettext("The lock stumps your efforts to pick it.") })
  end
  -- A bionic does all the hard work.
  if not perfect then practice = practice + 2 ^ skill + 1 end
  user:practice(skill_mechanics, math.floor(practice), max_skill_to_practice, false)

  if not perfect and lock_roll + gapi.rng(1, 30) > pick_roll then
    if map:has_flag_at("ALARMED", pos) then
      user:sound_alarm({ volume = "90 dB", category = "alarm" })
      user:call_police()
    elseif lock.vehicle and lock.vehicle:has_security_working() then
      lock.vehicle:set_alarm_on(true)
    end
  end
  if destroyed and tool then tool:detach() end
end

---@param pos TripointBubMs
---@param action string
---@return boolean
local has_examine_action = function(pos, action)
  local map = gapi.get_map()
  return map:get_ter_at(pos):obj():has_examine_action(action) or map:get_furn_at(pos):obj():has_examine_action(action)
end

---Breaks the hacking tool, or drains the user if a bionic did the work.
---@param opts { bionic: boolean, ruined: boolean }
function Character:short_circuit(opts)
  self:tell({ text = locale.gettext("You cause a short circuit!") })
  if opts.bionic then
    self:mod_power_level(Energy.from_kilojoule(-hack_energy))
  else
    self:use_charges(item_electrohack, hack_charges)
  end
  if not opts.ruined then return end
  if opts.bionic then
    self:tell({ kind = MsgType.bad, text = locale.gettext("Your power is drained!") })
    self:mod_power_level(Energy.from_kilojoule(-gapi.rng(hack_energy, self:get_power_level():to_kilojoule())))
  else
    self:tell({ kind = MsgType.bad, text = locale.gettext("Your electrohack is ruined!") })
    self:use_amount(item_electrohack, 1)
  end
end

---The first of the values says whether a bionic does the work.
---@param params LuaActivityCallbackParams
activities.HACKING_FINISH = function(params)
  local user = params.user
  local map = gapi.get_map()
  local pos = place_of(params)
  user:practice(skill_computer, 20, max_skill_to_practice, false)
  -- Four points of intelligence are worth one skill level, counted from 8.
  local insight = user.int_cur - 8
  local level = user:get_skill_level(skill_computer) + (insight < 0 and -(-insight // 4) or insight // 4)
  -- Only skilled supergeniuses never cause a short circuit, but the odds are low with some skill.
  local success = math.ceil(gapi.normal_roll(level, 5))

  if success < 0 then
    user:short_circuit({ bionic = params.activity.values[1] == 1, ruined = success <= -5 })
    gapi.send_event("triggers_alarm", { character = user })
    user:sound_alarm({ volume = "120 dB", category = "music" })
    if pos.z > 0 then user:call_police() end
  elseif success < 6 then
    user:tell({ text = locale.gettext("You fail the hack, but no alarms are triggered.") })
  elseif has_examine_action(pos, "pay_gas") then
    local routed = route_fuel(pos)
    if routed then
      user:tell({ text = locale.gettext("You hack the terminal and route all available fuel to your pump!") })
      gapi.sound({
        pos = pos,
        volume = "40 dB",
        category = "activity",
        text = locale.gettext("Glug Glug Glug Glug Glug Glug Glug Glug Glug"),
        id = "tool",
        variant = "gaspump",
        source = user,
      })
    elseif routed == false then
      user:tell({ text = locale.gettext("Nothing happens.") })
    end
  elseif has_examine_action(pos, "cardreader") then
    user:tell({ text = locale.gettext("You activate the panel!") })
    user:tell({ kind = MsgType.good, text = locale.gettext("The nearby doors unlock.") })
    map:set_ter_at(pos, TerId.new("t_card_reader_broken"):int_id())
    map:open_locked_doors_near(pos)
  elseif has_examine_action(pos, "gunsafe_el") then
    user:tell({ kind = MsgType.good, text = locale.gettext("The door on the safe swings open.") })
    map:set_furn_at(pos, FurnId.new("f_gunsafe_o"):int_id())
  end
end

return activities
