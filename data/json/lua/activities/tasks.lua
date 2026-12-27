-- Short tasks: pulping corpses, starting a fire, first aid, cracking a safe, reprogramming a robot,
-- playing games, trying to sleep, and an NPC that walks up to an animal to ride it.

local common = require("lua/activities/common")
local one_in = common.one_in
local x_in_y = common.x_in_y

local activity_find_mount = ActivityTypeId.new("ACT_FIND_MOUNT")
local effect_ai_waiting = EffectTypeId.new("ai_waiting")
local effect_pet = EffectTypeId.new("pet")
local effect_sleep = EffectTypeId.new("sleep")
local flag_messy = JsonFlagId.new("MESSY")
local flag_pulped = JsonFlagId.new("PULPED")
local flag_requires_tinder = JsonFlagId.new("REQUIRES_TINDER")
local flag_use_ups = JsonFlagId.new("USE_UPS")
local item_ups = ItypeId.new("UPS")
local morale_game = MoraleTypeDataId.new("morale_game")
local part_torso = BodyPartTypeId.new("torso")
local skill_computer = SkillId.new("computer")
local skill_mechanics = SkillId.new("mechanics")
local skill_survival = SkillId.new("survival")

local damage_per_level = 1000

---@class Pulping
---@field user Character
---@field pos TripointBubMs
---@field effort integer @stamina of one hit
---@field power number
---@field messy boolean

---@param params LuaActivityCallbackParams
---@return Pulping
local plan_pulping = function(params)
  local user = params.user
  local weapon = user:wielded_items()[1]
  local bash, cut, messy = 0, 0, false
  if weapon then
    bash = weapon:get_melee_damage(DamageType.DT_BASH)
    -- Stabbing weapons are a lot less effective.
    cut =
      math.max(weapon:get_melee_damage(DamageType.DT_CUT), weapon:get_melee_damage(DamageType.DT_STAB) // 2)
    messy = weapon:has_flag(flag_messy)
  end
  -- Strength helps with diminishing returns.
  local effort = math.max(0, user.str_cur + bash)
  return {
    user = user,
    pos = gapi.abs_to_bub(params.activity.placement),
    effort = effort,
    power = math.sqrt(effort * math.max(0, cut + 1)) * (40 + user:get_skill_level(skill_survival) * 5),
    messy = messy,
  }
end

---Whether a corpse can rise again and may be smashed.
---@param avoid_acid boolean
---@return boolean
function Item:needs_pulping(avoid_acid)
  if not self:is_corpse() then return false end
  local kind = self:get_mtype():obj()
  if not kind:has_flag(MonsterFlag.REVIVES) and kind.zombify_into:is_null() then return false end
  local blood = kind:get_blood_type()
  return not (avoid_acid and blood and blood:obj().has_acid)
end

---Splatters blood over the tiles around. A bit random, so that it looks cooler.
---@param pulping Pulping
---@param corpse Item
local splatter = function(pulping, corpse)
  local power = pulping.power
  local radius = pulping.messy and 2 or 1
  if x_in_y(power, 500) then radius = radius + 1 end
  if x_in_y(power, 1000) then radius = radius + 1 end
  local kind = corpse:get_mtype():obj()
  local type = pulping.messy and x_in_y(power, 10000) and kind:get_gib_type() or kind:get_blood_type()
  if type then gapi.get_map():splatter({ pos = pulping.pos, type = type, trails = 1, radius = radius }) end
end

---Smashes a corpse until it is pulped or the turn is over. Returns the moves that are spent by then,
---or nil if the turn is over.
---@param opts { pulping: Pulping, corpse: Item, moves: integer, on_pulped: fun() }
---@return integer?
local smash = function(opts)
  local pulping = opts.pulping
  local user = pulping.user
  local corpse = opts.corpse
  local moves = opts.moves
  local size = corpse:volume():to_milliliter() // 250
  while corpse:get_damage() < corpse:get_max_damage() do
    if x_in_y(pulping.power, size) then
      corpse:mod_damage(damage_per_level, DamageType.DT_BASH)
      if corpse:get_damage() == corpse:get_max_damage() then opts.on_pulped() end
    end
    if x_in_y(pulping.power, size) then splatter(pulping, corpse) end

    user:mod_stamina(-pulping.effort)
    -- It may not be butchery, but it involves some zombie anatomy.
    if one_in(4) then user:practice(skill_survival, 2, 2, false) end

    local stamina = user:get_stamina() / user:get_stamina_max()
    moves = common.truncate(moves + 100 / math.max(0.25, stamina))
    if stamina < 0.33 or user:is_npc() then
      user:set_moves(math.min(0, user:get_moves() - moves))
      return nil
    end
    if moves >= user:get_moves() then
      user:mod_moves(-moves)
      return nil
    end
  end
  return moves
end

---@param params LuaActivityCallbackParams
local pulp_turn = function(params)
  local activity = params.activity
  local pulping = plan_pulping(params)
  if pulping.power <= 0 then
    params.user:add_msg_player_or_npc(
      MsgType.bad,
      locale.gettext("You are unable to pulp the corpse."),
      locale.gettext("<npcname> is unable to pulp the corpse.")
    )
    activity.moves_left = 0
    return
  end

  local avoid_acid = false
  for _, value in ipairs(activity.str_values) do
    if value == "auto_pulp_no_acid" then avoid_acid = true end
  end

  -- `index` counts the corpses that are done.
  local count = function() activity.index = activity.index + 1 end
  local moves = 0
  for _, corpse in ipairs(gapi.get_map():get_items_at(pulping.pos):items()) do
    if corpse:needs_pulping(avoid_acid) then
      local spent = smash({ pulping = pulping, corpse = corpse, moves = moves, on_pulped = count })
      if not spent then return end
      moves = spent
      corpse:set_flag(flag_pulped)
    end
  end

  activity.moves_left = 0
  local pulped = activity.index
  if pulped == 0 then
    params.user:add_msg({
      type = MsgType.bad,
      player = locale.gettext("The corpse moved before you could finish smashing it!"),
    })
    return
  end
  params.user:add_msg_player_or_npc(
    MsgType.neutral,
    locale.vgettext("The corpse is thoroughly pulped.", "The corpses are thoroughly pulped.", pulped),
    locale.vgettext("<npcname> finished pulping the corpse.", "<npcname> finished pulping the corpses.", pulped)
  )
end

---@param params LuaActivityCallbackParams
local pulp_finish = function(params)
  local npc = params.user:as_npc()
  if npc then npc:revert_after_activity() end
end

---@param params LuaActivityCallbackParams
local start_fire_turn = function(params)
  local user = params.user
  local activity = params.activity
  local map = gapi.get_map()
  local pos = gapi.abs_to_bub(activity.placement)
  local tool = activity.tools[1]
  local lost = function()
    gapi.add_msg(MsgType.bad, locale.gettext("You have lost the item you were using to start the fire."))
    user:cancel_activity()
  end
  if not tool then return lost() end

  local needs_tinder = tool:has_flag(flag_requires_tinder)
  if not map:is_flammable(pos) or (needs_tinder and not map:has_tinder_at(pos)) then
    activity:bring_fuel(user)
    if not map:is_flammable(pos) then
      user:add_msg({ type = MsgType.info, player = locale.gettext("There's nothing to light there.") })
      user:cancel_activity()
      return
    end
  end
  if needs_tinder and not map:has_tinder_at(pos) then
    user:add_msg({ type = MsgType.info, player = locale.gettext("This item requires tinder to light.") })
    user:cancel_activity()
    return
  end

  local light = tool:get_firestarter_light(user:get_pos_ms())
  if not light then return lost() end
  user:set_moves(0)
  activity:advance(light)
  if light < 0.1 then
    gapi.add_msg(
      MsgType.bad,
      locale.gettext("There is not enough sunlight to start a fire now.  You stop trying.")
    )
    user:cancel_activity()
  end
end

---@param params LuaActivityCallbackParams
local start_fire_finish = function(params)
  local user = params.user
  local tool = params.activity.tools[1]
  if not tool or not tool:find_usable("firestarter") then
    gdebug.debugmsg("starting a fire: the tool is gone")
    return
  end
  local type = tool:get_type():obj()
  if type:can_have_charges() then
    local charges = type:charges_to_use()
    if tool:has_flag(flag_use_ups) then user:use_charges(item_ups, charges) end
    user:consume_charges(tool, charges)
  end
  -- The game keeps in `index` how much the attempt teaches.
  user:practice(skill_survival, params.activity.index, 5, false)
  user:light_fire(gapi.abs_to_bub(params.activity.placement))
end

---@param params LuaActivityCallbackParams
local first_aid_finish = function(params)
  local medicine = params.activity:get_target(1)
  local part = params.activity.str_values[1]
  if not medicine or not part or not params.user:treat_part({ item = medicine, part = BodyPartTypeId.new(part) }) then
    gdebug.debugmsg("first aid: the medicine is gone")
  end
end

---@param params LuaActivityCallbackParams
local cracking_turn = function(params)
  local user = params.user
  -- Good mechanics feel the tumblers.
  if user:is_deaf() and user:get_skill_level(skill_mechanics) < 5 then
    gapi.add_msg(MsgType.bad, locale.gettext("You can't hear the tumblers anymore, so you stop."))
    params.activity:set_to_null()
  end
end

---@param params LuaActivityCallbackParams
local cracking_finish = function(params)
  params.user:add_msg({
    type = MsgType.good,
    player = locale.gettext("With a satisfying click, the lock on the safe opens!"),
  })
  gapi.get_map():set_furn_at(gapi.abs_to_bub(params.activity.placement), FurnId.new("f_safe_c"):int_id())
end

---HackPRO targets electronic monsters regardless of species.
---@param robot Monster
---@return boolean
function Character:can_override_robot(robot)
  return not robot:is_dead_or_dying()
    and robot:has_flag(MonsterFlag.ELECTRONIC)
    and robot.friendly == 0
    and assert(self:bub_pos():rl_dist(robot:bub_pos())) <= 10
end

---The robot that the user reprograms, or nil after saying that it is lost.
---@param params LuaActivityCallbackParams
---@return Monster?
local find_robot = function(params)
  local robot = params.activity.monsters[1]
  if robot and params.user:can_override_robot(robot) then return robot end
  params.user:add_msg({ player = locale.gettext("Target lost.  IFF override failed.") })
end

---@param params LuaActivityCallbackParams
local robot_control_turn = function(params)
  if not find_robot(params) then params.activity:set_to_null() end
end

---@param params LuaActivityCallbackParams
local robot_control_finish = function(params)
  local user = params.user
  local robot = find_robot(params)
  if not robot then return end
  local name = robot:get_name()
  user:add_msg({ player = string.format(locale.gettext("You unleash your override attack on the %s."), name) })

  local success = gapi.roll_robot_override(user, { robot = robot })
  if success >= 0 then
    user:add_msg({ player = string.format(locale.gettext("You successfully override the %s's IFF protocols!"), name) })
    robot.friendly = -1
    if robot:has_flag(MonsterFlag.RIDEABLE_MECH) then robot:add_effect(effect_pet, TimeDuration.from_turns(1)) end
  elseif success >= -2 then
    user:add_msg({
      player = string.format(locale.gettext("The %s short circuits as you attempt to reprogram it!"), name),
    })
    robot:apply_damage(user, part_torso:int_id(), gapi.rng(1, 10), false)
    if not robot:is_dead() and one_in(3) then
      user:add_msg({ player = locale.gettext("…and turns friendly!") })
      -- One in three stays friendly.
      robot.friendly = one_in(3) and -1 or gapi.rng(5, 40)
    end
  else
    user:add_msg({ player = locale.gettext("…but the robot refuses to acknowledge you as an ally!") })
  end
  user:practice(skill_computer, 10, 99, false)
end

---@param params LuaActivityCallbackParams
local generic_game_turn = function(params)
  if not gapi.once_every(TimeDuration.from_minutes(1)) then return end
  params.user:add_morale(
    morale_game,
    2,
    20,
    TimeDuration.from_hours(3),
    TimeDuration.from_minutes(30),
    true
  )
end

---@param params LuaActivityCallbackParams
local game_turn = function(params)
  local user = params.user
  local device = params.activity:get_target(1)
  if not device then
    params.activity:set_to_null()
    return
  end
  if not gapi.once_every(TimeDuration.from_minutes(1)) then return end
  local missing = device:ammo_required()
  missing = missing - device:ammo_consume(missing, user:get_pos_ms())
  if missing <= 0 then return end
  if device:has_flag(flag_use_ups) and user:use_charges_if_avail(item_ups, missing) then return end
  params.activity.moves_left = 0
  gapi.add_msg(
    MsgType.info,
    string.format(locale.gettext("The %s runs out of batteries."), device:tname(1, true, 0))
  )
end

---Walks up to the animal that the NPC wants to ride, and gets on.
---@param params LuaActivityCallbackParams
local find_mount_turn = function(params)
  params.activity:set_to_null()
  local rider = params.user:as_npc()
  if not rider then return end
  local mount = rider:get_chosen_mount()
  if not mount then
    rider:revert_after_activity()
    return
  end

  if (rider:get_pos_ms():rl_dist(mount:get_pos_ms()) or math.huge) <= 1 then
    mount:remove_effect(effect_ai_waiting)
    rider:revert_after_activity()
    if rider:can_mount(mount) then
      rider:forget_chosen_mount()
      rider:mount_creature(mount)
    end
  elseif rider:walk_next_to(mount:get_pos_ms(), activity_find_mount) then
    mount:add_effect(effect_ai_waiting, TimeDuration.from_turns(40))
  else
    rider:revert_after_activity()
    mount:remove_effect(effect_ai_waiting)
  end
end

---Asks whether to go on. `sleep_query` on the character keeps the answer not to ask again.
---@param params LuaActivityCallbackParams
local ask_to_keep_trying = function(params)
  local user = params.user
  if user:get_value("sleep_query") == "false" then return end
  local menu = UiList.new()
  menu:text(locale.gettext("You have trouble sleeping, keep trying?"))
  menu:add_choice({ text = locale.gettext("Stop trying to fall asleep and get up."), hotkey = "S" })
  menu:add_choice({ text = locale.gettext("Continue trying to fall asleep."), hotkey = "c" })
  menu:add_choice({ text = locale.gettext("Continue trying to fall asleep and don't ask again."), hotkey = "C" })
  local answer = menu:query()
  if answer <= 0 then
    params.activity:set_to_null()
  elseif answer == 2 then
    user:set_value("sleep_query", "false")
  end
end

---@param params LuaActivityCallbackParams
local try_sleep_turn = function(params)
  local user = params.user
  if user:has_effect(effect_sleep) then return end
  if user:roll_can_sleep() then
    params.activity:set_to_null()
    user:fall_asleep()
    user:remove_value("sleep_query")
  elseif one_in(1000) then
    user:add_msg({ player = locale.gettext("You toss and turn…") })
  end
  if gapi.once_every(TimeDuration.from_minutes(30)) then ask_to_keep_trying(params) end
end

---@param params LuaActivityCallbackParams
local try_sleep_finish = function(params)
  if params.user:has_effect(effect_sleep) then return end
  params.user:add_msg({ player = locale.gettext("You try to sleep, but can't…") })
end

return {
  CRACKING_TURN = cracking_turn,
  CRACKING_FINISH = cracking_finish,
  FIND_MOUNT_TURN = find_mount_turn,
  FIRSTAID_FINISH = first_aid_finish,
  GAME_TURN = game_turn,
  GENERIC_GAME_TURN = generic_game_turn,
  PULP_TURN = pulp_turn,
  PULP_FINISH = pulp_finish,
  ROBOT_CONTROL_TURN = robot_control_turn,
  ROBOT_CONTROL_FINISH = robot_control_finish,
  START_FIRE_TURN = start_fire_turn,
  START_FIRE_FINISH = start_fire_finish,
  TRY_SLEEP_TURN = try_sleep_turn,
  TRY_SLEEP_FINISH = try_sleep_finish,
}
