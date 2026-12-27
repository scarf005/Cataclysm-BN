-- Special attacks that take hold of someone, pull them or carry them away.

require("lua/monster_attacks/methods")
local common = require("lua/monster_attacks/common")
local one_in, fill = common.one_in, common.fill

local bp_torso = BodyPartTypeId.new("torso")
local effect_dragging = EffectTypeId.new("dragging")
local effect_grabbed = EffectTypeId.new("grabbed")
local effect_grabbing = EffectTypeId.new("grabbing")
local effect_operating = EffectTypeId.new("operating")
local effect_under_operation = EffectTypeId.new("under_operation")
local item_anesthetic = ItypeId.new("anesthetic")
local item_badge_doctor = ItypeId.new("badge_doctor")
local mon_defective_nursebot = MonsterTypeId.new("mon_nursebot_defective")
local mon_gasbag_crawler = MonsterTypeId.new("mon_zombie_gasbag_crawler")
local mon_gasbag_impaler = MonsterTypeId.new("mon_zombie_gasbag_impaler")

local attacks = {}
---@type table<string, MonsterAttackWhen>
local when = {}

---@param weapon Item
local function magnetic(weapon)
  if weapon:has_flag(JsonFlagId.new("NO_UNWIELD")) then return false end
  for _, id in ipairs({ "iron", "hardsteel", "steel", "budget_steel" }) do
    if weapon:is_made_of(MaterialTypeId.new(id)) then return true end
  end
  return false
end

---A clear shot spends the cooldown. Only pulling a magnetic weapon costs moves.
when.PULL_METAL_WEAPON = { has_target = true }
---@param params MonsterAttackParams
function attacks.PULL_METAL_WEAPON(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target or not monster:sees(target) then return false end
  if not gapi.get_map():physical_clear_path({ from = monster:get_pos_ms(), to = target:get_pos_ms(), range = 12 }) then return false end
  local foe = target:as_character()
  local weapon = foe and foe:get_weapon()
  if not foe or not weapon or not magnetic(weapon) then return true end
  monster:mod_moves(-150)
  local base = 100
  if foe.str_cur > 4 then base = math.max(0, 100 - 6 * (foe.str_cur - 6 + foe:get_skill_level(SkillId.new("melee")))) end
  local kind = foe:is_avatar() and MsgType.bad or MsgType.neutral
  if gapi.rng(1, 100) > Monster.metal_pull_chance(base, monster:tiles_to(foe)) then
    foe:add_msg({
      type = kind,
      player = fill(locale.gettext("The %s unsuccessfully attempts to pull your weapon away."), monster:name(1)),
      npc = fill(locale.gettext("The %s unsuccessfully attempts to pull <npcname>'s weapon away."), monster:name(1)),
    })
    return true
  end
  local name = weapon:full_name()
  local text = fill(locale.gettext("%s is pulled away from your hands!"), name)
  foe:add_msg({ type = kind, player = text, npc = fill(locale.gettext("%s is pulled away from <npcname>'s hands!"), name) })
  monster:take_weapon(foe)
  if foe:has_activity(ActivityTypeId.new("ACT_RELOAD")) then foe:cancel_activity() end
  local npc = foe:as_npc()
  if foe:is_avatar() then
    gapi.popup(text)
  elseif npc and npc:is_following() then
    gapi.popup(fill(locale.gettext("%1$s is pulled away from %2$s's hands!"), name, npc:get_name()))
  end
  return true
end

---Marks the monster and the target as holding each other, on top of any other grab.
---@param opts { target: Creature, strength: integer }
function Monster:hold(opts)
  local target = opts.target
  local before = target:get_effect_int(effect_grabbed)
  -- A shorter time would end the grab at once.
  local duration = TimeDuration.from_turns(2)
  self:add_effect(effect_grabbing, duration)
  target:add_effect(effect_grabbed, duration, bp_torso, before + opts.strength)
end

---Whether someone breaks the grip of the monster as it closes, and says how.
---@param who Character
---@return boolean
function Monster:is_shaken_off(who)
  local texts = who:get_grab_break_texts()
  local mtype = self:get_type():obj()
  if not texts or gapi.rng(0, who:get_dex()) <= gapi.rng(0, mtype.melee_sides + mtype.melee_dice) then return false end
  if who:has_effect(effect_grabbed) then
    who:add_msg({
      type = MsgType.info,
      player = fill(locale.gettext("The %s tries to grab you as well, but you bat it away!"), self:name(1)),
    })
    return true
  end
  local weapon = who:get_weapon()
  local can_throw = not who:is_armed() or (weapon ~= nil and who:style_has_weapon(weapon:get_type()))
  if who:is_throw_immune() and can_throw then
    who:add_msg({
      type = MsgType.info,
      player = fill(locale.gettext("The %s tries to grab you…"), self:name(1)),
    })
    self:thrown_by_target()
  else
    who:add_msg({
      type = MsgType.info,
      player = fill(texts.player, self:name(1)),
      npc = fill(texts.npc, self:name(1)),
    })
  end
  return true
end

---Reaches for the target, which stands next to the monster. It can still get away.
---@param target Creature
function Monster:reach_for(target)
  if
    self:is_evaded({
      target = target,
      player = fill(locale.gettext("The %s gropes at you, but you dodge!"), self:name(1)),
      npc = fill(locale.gettext("The %s gropes at <npcname>, but they dodge!"), self:name(1)),
      type = target:choose_msg_type({ avatar = MsgType.warning, other = MsgType.info }),
      reflex = true,
    })
  then
    self:mod_moves(-40)
    return
  end
  local who = target:as_character()
  if who and self:is_shaken_off(who) then return end

  self:hold({ target = target, strength = self:get_grab_strength() })
  target:add_msg({
    type = MsgType.bad,
    player = fill(locale.gettext("The %s grabs you!"), self:name(1)),
    npc = fill(locale.gettext("The %s grabs <npcname>!"), self:name(1)),
  })
  if who and who:is_avatar() and who:is_hauling() then who:stop_hauling() end
  -- A hit to use up our moves
  self:melee_attack(target)
  -- Set up a bite on the next turn
  if self:has_special_attack("BITE") then self:set_special_attack_cooldown("BITE", 1) end
end

---Like `reach_for`, if the monster has its hands free and the target is next to it.
---@param target Creature
function Monster:try_to_grab(target)
  if self:can_act() and self:is_adjacent(target, false) and not self:has_effect(effect_grabbing) then
    self:reach_for(target)
  end
end

when.GRAB = { can_act = true, target_adjacent = true, without_effect = "grabbing" }
---@param params MonsterAttackParams
function attacks.GRAB(params)
  local target = params.monster:attack_target()
  if not target then return false end
  params.monster:reach_for(target)
  return true
end

when.GRAB_DRAG = { can_act = true, target_within = 1 }
---@param params MonsterAttackParams
function attacks.GRAB_DRAG(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  local name = monster:name(1)
  if target:has_effect(effect_under_operation) then
    target:add_msg({
      type = MsgType.good,
      player = fill(locale.gettext("The %s tries to drag you, but you're securely fastened in the autodoc."), name),
      npc = fill(locale.gettext("The %s tries to drag <npcname>, but they're securely fastened in the autodoc."), name),
    })
    return false
  end

  monster:try_to_grab(target)
  if not target:has_effect(effect_grabbed) then return false end

  local from, held_at = monster:get_pos_ms(), target:get_pos_ms()
  local back = TripointBubMs.new(2 * from.x - held_at.x, 2 * from.y - held_at.y, 2 * from.z - held_at.z)
  local mtype = monster:get_type():obj()
  if monster:can_move_to(back) and target:stability_roll() < common.dice({ count = mtype.melee_sides, sides = mtype.melee_dice }) then
    monster:move_to(back, false, false, 1.0)
    -- The monster may not have moved, or something else took its place.
    if not gapi.is_empty(from) then return false end
    local who = target:as_character()
    if who and who.in_vehicle then gapi.get_map():unboard_vehicle_at(held_at) end
    target:set_pos_ms(from)
    target:add_msg({
      type = MsgType.bad,
      player = fill(locale.gettext("You are dragged behind the %s!"), name),
      npc = fill(locale.gettext("<npcname> gets dragged behind the %s!"), name),
    })
  else
    target:add_msg({
      type = MsgType.good,
      player = fill(locale.gettext("You resist the %s as it tries to drag you!"), name),
      npc = fill(locale.gettext("<npcname> resist the %s as it tries to drag them!"), name),
    })
  end
  monster:hold({ target = target, strength = 3 })
  return true
end

---Whether nothing is in the way of long arms: bars, furniture, vehicles and creatures are.
---@param target Creature
---@return boolean
function Monster:has_free_line_to(target)
  local map = gapi.get_map()
  local from, to = self:get_pos_ms(), target:get_pos_ms()
  if map:has_floor_between(from, to) then return false end
  local last = from
  for _, step in ipairs(map:find_clear_path(from, to)) do
    if step ~= to and step ~= from and not gapi.is_empty(step) then return false end
    if map:is_obstructed_by_vehicle(last, step) then return false end
    last = step
  end
  return true
end

---Pulls a target that is 2 or 3 tiles away to the monster and grabs it. Returns false if it could not try.
---@param target Creature
---@return boolean
function Monster:pull_in(target)
  if self:has_effect(effect_grabbing) or not self:has_free_line_to(target) then return false end
  local seen = self:is_seen()
  self:mod_moves(-150)
  if
    self:is_evaded({
      target = target,
      player = fill(locale.gettext("The %s's arms fly out at you, but you dodge!"), self:name(1)),
      npc = fill(locale.gettext("The %s's arms fly out at <npcname>, but they dodge!"), self:name(1)),
      type = target:choose_msg_type({ avatar = MsgType.warning, other = MsgType.info }),
      reflex = true,
    })
  then
    self:mod_moves(-200)
    return true
  end

  local mtype = self:get_type():obj()
  local strength = math.max(mtype.melee_sides * mtype.melee_dice // 10, self:get_grab_strength())
  target:pull_towards({ pos = self:get_pos_ms(), distance = math.min(strength, self:tiles_to(target) + 1) })
  if seen then
    local body = mtype:get_body_type()
    local has_arms = body == "human" or body == "angel"
    local text = has_arms and locale.gettext("%1$s's arms fly out and pull and grab %2$s!")
      or locale.gettext("%1$s reaches out and pulls %2$s!")
    gapi.add_msg(fill(text, self:disp_name(false, true), target:disp_name(false, false)))
  end
  self:hold({ target = target, strength = 4 })
  return true
end

when.RANGED_PULL = { target_within = 3, without_effect = "grabbing" }
---@param params MonsterAttackParams
function attacks.RANGED_PULL(params)
  local monster = params.monster
  local target = monster:attack_target()
  return target ~= nil and monster:tiles_to(target) > 1 and monster:pull_in(target)
end

function Monster:roar()
  self:make_sound({
    volume = "120 dB",
    category = "alert",
    text = locale.gettext("a deafening roar!"),
    id = "shout",
    variant = "roar",
  })
end

---Lets a gasbag zombie tear itself out of the flesh of the monster.
function Monster:shed_gasbag()
  local kind = one_in(2) and mon_gasbag_impaler or mon_gasbag_crawler
  local pos = self:get_pos_ms()
  local summoned = gapi.place_critter_around(kind, pos, 1)
  if not summoned then return end
  self:mod_moves(-100)
  summoned:make_ally(self)
  gapi.get_map():propagate_field({
    pos = pos,
    field = FieldTypeId.new("fd_gibs_flesh"):int_id(),
    amount = 75,
    max_intensity = 1,
  })
  if self:is_seen() then
    local text = locale.gettext("A %s struggles to pull itself free from the %s!")
    gapi.add_msg(MsgType.warning, fill(text, summoned:name(1), self:name(1)))
  end
end

-- Without a target it only roars now and then.
when.FLESH_TENDRIL = { { has_target = true }, { one_in = 70 } }
---@param params MonsterAttackParams
function attacks.FLESH_TENDRIL(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then
    gapi.add_msg(locale.gettext("The floor trembles underneath your feet."))
    monster:mod_moves(-200)
    monster:roar()
    return false
  end

  local dist = monster:tiles_to(target)
  if dist > 3 and one_in(12) then
    monster:shed_gasbag()
    return true
  end
  if (dist == 2 or dist == 3) and one_in(4) then
    -- It pulls you towards itself and then knocks you away.
    local pulled = monster:pull_in(target)
    if pulled and one_in(4) then monster:roar() end
    return pulled
  end
  if dist <= 1 then
    if one_in(8) then
      local mtype = monster:get_type():obj()
      local direction = gapi.angle_to(monster:get_pos_ms(), target:get_pos_ms())
      gapi.fling_creature(target, direction, mtype.melee_sides * mtype.melee_dice * 3, false)
    else
      monster:try_to_grab(target)
    end
  end
  return false
end

---The nearest person with bionics whom the monster can walk to.
---@return Character?
function Monster:find_patient()
  local map, pos = gapi.get_map(), self:get_pos_ms()
  ---@type Character?, integer
  local nearest, nearest_distance = nil, 7
  for _, creature in ipairs(map:get_creatures_in_radius(pos, 6)) do
    local who = creature:as_character()
    if who and who:has_any_bionic() and self:sees(who) then
      local dist = self:tiles_to(who)
      local way = { from = pos, to = who:get_pos_ms(), range = 10, cost_min = 0, cost_max = 100 }
      if dist < nearest_distance and map:clear_path(way) then
        nearest, nearest_distance = who, dist
      end
    end
  end
  return nearest
end

---Speaks to whoever else holds the patient, and pushes them away unless they are nurses too.
---@param patient Character
function Monster:claim_patient(patient)
  for _, creature in ipairs(gapi.get_map():get_creatures_in_radius(patient:get_pos_ms(), 1)) do
    local other = creature:as_monster()
    if other and other:get_pos_ms() ~= self:get_pos_ms() then
      local is_nurse = other:get_type() == mon_defective_nursebot
      self:make_sound({
        volume = "60 dB",
        category = "electronic_speech",
        text = is_nurse
            and locale.gettext('a soft robotic voice say, "Greetings kinbot.  Please take good care of this patient."')
          or locale.gettext(
            'a soft robotic voice say, "Unhand this patient immediately!  If you keep interfering with the procedure I\'ll be forced to call law enforcement."'
          ),
      })
      if is_nurse then
        -- Situation is under control no need to intervene;
        self.anger = 0
        return
      end
      self:push_to({ pos = other:get_pos_ms(), boost = 6 })
    end
  end
end

when.OPERATE = { without_effect = "dragging" }
---@param params MonsterAttackParams
function attacks.OPERATE(params)
  local monster = params.monster
  if monster:has_effect(effect_operating) then return false end
  local you = gapi.get_avatar()
  local seen = monster:is_seen()
  local is_friend = monster:attitude_to(you) == Attitude.Friendly

  if seen and one_in(100) then
    monster:show({ text = locale.gettext("The %s is scanning its surroundings."), type = MsgType.info })
  end
  if seen and (is_friend or you:is_wearing(item_badge_doctor)) and one_in(100) then
    monster:show({ text = locale.gettext("The %s doesn't seem to register you as a doctor."), type = MsgType.info })
  end
  if seen and (monster:get_ammo(item_anesthetic) or 0) == 0 then
    if one_in(100) then
      monster:show({
        text = locale.gettext("The %s looks at its empty anesthesia kit with a dejected look."),
        type = MsgType.info,
      })
    end
    return false
  end

  local patient = monster:find_patient()
  if not patient then
    monster.anger = 0
    return false
  end
  -- 50% chance to not turn hostile again
  if is_friend and one_in(2) then return false end
  if seen then
    local text = locale.gettext("The %1$s scans %2$s and seems to detect something.")
    gapi.add_msg(MsgType.info, fill(text, monster:name(1), patient:disp_name(false, false)))
  end
  monster.friendly = 0
  monster.anger = 100
  local couches = gapi.get_map():find_tiles({ pos = monster:get_pos_ms(), radius = 10, flag = "AUTODOC_COUCH" })
  if #couches == 0 then
    local text = locale.gettext("The %s looks for something but doesn't seem to find it.")
    gapi.add_msg(MsgType.info, fill(text, monster:name(1)))
    monster.anger = 0
    return false
  end
  -- Should designate target as the attack_target
  monster:set_move_target(patient:get_pos_ms())

  if patient:has_effect(effect_grabbed) then
    monster:claim_patient(patient)
    return false
  end
  monster:try_to_grab(patient)
  if not patient:has_effect(effect_grabbed) then return false end
  monster:set_dragged_foe(patient)
  monster:add_effect(effect_dragging, TimeDuration.from_turns(1))
  return true
end

return common.with_conditions(attacks, when)
