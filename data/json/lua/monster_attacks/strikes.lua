-- Special attacks with claws, teeth, limbs and the moves of combat bionics.

require("lua/monster_attacks/methods")
local common = require("lua/monster_attacks/common")
local one_in, fill = common.one_in, common.fill

local effect_bite = EffectTypeId.new("bite")
local effect_bleed = EffectTypeId.new("bleed")
local effect_blind = EffectTypeId.new("blind")
local effect_corroding = EffectTypeId.new("corroding")
local effect_downed = EffectTypeId.new("downed")
local effect_infected = EffectTypeId.new("infected")
local effect_stunned = EffectTypeId.new("stunned")
local flag_no_unwield = JsonFlagId.new("NO_UNWIELD")
local part_eyes = BodyPartTypeId.new("eyes")
local part_head = BodyPartTypeId.new("head")
local part_torso = BodyPartTypeId.new("torso")
local skill_melee = SkillId.new("melee")

local attacks = {}
---@type table<string, MonsterAttackConditions>
local when = {}

---@param _ MonsterAttackParams
function attacks.NONE(_) return true end

when.SMASH = { can_act = true }
---@param params MonsterAttackParams
function attacks.SMASH(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target or not monster:is_adjacent(target, false) or target:has_flag(MonsterFlag.IMMOBILE) then return false end

  monster:mod_moves(-400)
  local dodged = monster:is_evaded({
    target = target,
    player = fill(locale.gettext("The %s takes a powerful swing at you, but you dodge it!"), monster:name(1)),
    npc = fill(locale.gettext("The %s takes a powerful swing at <npcname>, who dodges it!"), monster:name(1)),
  })
  if dodged then return true end

  local name = monster:disp_name(false, false)
  target:add_msg({
    player = fill(locale.gettext("A blow from %1$s sends %2$s flying!"), name, target:disp_name(false, false)),
    npc = fill(locale.gettext("A blow from %s sends <npcname> flying!"), name),
  })
  local direction = gapi.angle_to(monster:get_pos_ms(), target:get_pos_ms())
  local kind = monster:get_type():obj()
  gapi.fling_creature(target, direction, kind.melee_sides * kind.melee_dice * 3, false)
  return true
end

---Shows what the monster does to its target, if the avatar sees the monster.
---@param opts { target: Creature, text: string } the text has places for both names
function Monster:show_with_target(opts)
  if not self:is_seen() then return end
  gapi.add_msg(fill(opts.text, self:disp_name(false, true), opts.target:disp_name(false, false)))
end

-- The acid also lands on the ground, whether or not the target dodges.
when.ACID_BARF = { can_act = true, target_adjacent = true }
---@param params MonsterAttackParams
function attacks.ACID_BARF(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  monster:mod_moves(-80)
  local acid = FieldTypeId.new("fd_acid"):int_id()
  gapi.get_map():add_field_at(target:get_pos_ms(), acid, 1, TimeDuration.from_turns(0))
  local dodged = monster:is_evaded({
    target = target,
    player = fill(locale.gettext("The %s barfs acid at you, but you dodge!"), monster:name(1)),
    npc = fill(locale.gettext("The %s barfs acid at <npcname>, but they dodge!"), monster:name(1)),
    type = target:choose_msg_type({ avatar = MsgType.warning, other = MsgType.info }),
    reflex = true,
  })
  if dodged then return true end

  local part = target:get_random_body_part(false)
  local damage = monster:strike_part({
    target = target,
    part = part,
    type = DamageType.DT_ACID,
    amount = gapi.rng(5, 12),
    npc_type = MsgType.info,
    hurt = {
      --~ 1$s is monster name, 2$s bodypart in accusative
      player = locale.gettext("The %1$s barfs acid on your %2$s for %3$d damage!"),
      --~ 1$s is monster name, 2$s bodypart in accusative
      npc = locale.gettext("The %1$s barfs acid on <npcname>'s %2$s for %3$d damage!"),
    },
    blocked = {
      player = locale.gettext("The %1$s barfs acid on your %2$s, but it washes off the armor!"),
      npc = locale.gettext("The %1$s barfs acid on <npcname>'s %2$s, but it washes off the armor!"),
    },
  })
  target:add_env_effect({
    effect = effect_corroding,
    part = part:str_id(),
    strength = 5,
    duration = TimeDuration.from_turns(damage // 2 + 5),
    effect_part = part:str_id(),
  })
  if damage > 0 and part:str_id() == part_eyes then
    target:add_env_effect({
      effect = effect_blind,
      part = part_eyes,
      strength = 3,
      duration = TimeDuration.from_minutes(1),
    })
  end
  target:on_hit(monster, part)
  return true
end

---A deep bite can get infected.
---@param part BodyPartTypeId
function Creature:infect_bite(part)
  if self:has_effect(effect_bite, part) then
    self:add_effect(effect_bite, TimeDuration.from_minutes(40), part)
  elseif self:has_effect(effect_infected, part) then
    self:add_effect(effect_infected, TimeDuration.from_minutes(25), part)
  else
    self:add_effect(effect_bite, TimeDuration.from_turns(1), part)
  end
end

when.STRETCH_BITE = { can_act = true, target_within = 3 }
---@param params MonsterAttackParams
function attacks.STRETCH_BITE(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  monster:mod_moves(-150)
  local obstacle = monster:find_obstacle_to({ target = target })
  if obstacle then
    local name = gapi.get_map():get_obstacle_name_at(obstacle)
    monster:add_effect(effect_stunned, TimeDuration.from_turns(6))
    target:add_msg({
      player = fill(locale.gettext("The %1$s stretches its head at you, but bounces off the %2$s"), monster:name(1), name),
      npc = fill(locale.gettext("The %1$s stretches its head at <npcname>, but bounces off the %2$s"), monster:name(1), name),
    })
    return true
  end
  local dodged = monster:is_evaded({
    target = target,
    player = fill(
      locale.gettext("The %s's head extends to bite you, but you dodge and the head sails past!"),
      monster:name(1)
    ),
    npc = fill(
      locale.gettext("The %s's head extends to bite <npcname>, but they dodge and the head sails past!"),
      monster:name(1)
    ),
    type = target:choose_msg_type({ avatar = MsgType.warning, other = MsgType.info }),
    reflex = true,
  })
  if dodged then
    monster:mod_moves(-150)
    monster:add_effect(effect_stunned, TimeDuration.from_turns(3))
    return true
  end

  local part = target:get_random_body_part(false)
  local damage = monster:strike_part({
    target = target,
    part = part,
    type = DamageType.DT_STAB,
    -- More damage due to the speed of the moving head
    amount = gapi.rng(5, 15),
    npc_type = MsgType.info,
    hurt = {
      --~ 1$s is monster name, 2$s bodypart in accusative
      player = locale.gettext("The %1$s's teeth sink into your %2$s!"),
      --~ 1$s is monster name, 2$s bodypart in accusative
      npc = locale.gettext("The %1$s's teeth sink into <npcname>'s %2$s!"),
    },
    blocked = {
      player = locale.gettext("The %1$s's head hits your %2$s, but glances off your armor!"),
      npc = locale.gettext("The %1$s's head hits <npcname>'s %2$s, but glances off armor!"),
    },
  })
  if damage > 0 and one_in(16 - damage) then target:infect_bite(part:str_id()) end
  target:on_hit(monster, part)
  return true
end

when.STRETCH_ATTACK = { can_act = true, target_within = 3 }
---@param params MonsterAttackParams
function attacks.STRETCH_ATTACK(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target or monster:tiles_to(target) < 2 then return false end
  monster:mod_moves(-100)
  local obstacle = monster:find_obstacle_to({ target = target })
  if obstacle then
    local name = gapi.get_map():get_obstacle_name_at(obstacle)
    target:add_msg({
      player = fill(locale.gettext("The %1$s thrusts its arm at you, but bounces off the %2$s."), monster:name(1), name),
      npc = fill(locale.gettext("The %1$s thrusts its arm at <npcname>, but bounces off the %2$s."), monster:name(1), name),
    })
    return true
  end
  local msg_type = target:choose_msg_type({ avatar = MsgType.warning, other = MsgType.info })
  target:add_msg({
    player = fill(locale.gettext("The %s thrusts its arm at you, stretching to reach you from afar."), monster:name(1)),
    npc = fill(locale.gettext("The %s thrusts its arm at <npcname>."), monster:name(1)),
    type = msg_type,
  })
  -- TODO: this asks for the reflexes of the avatar, even if the arm reaches for someone else
  if monster:dodge_check(target) or gapi.get_avatar():uncanny_dodge() then
    target:add_msg({
      player = locale.gettext("You evade the stretched arm and it sails past you!"),
      npc = locale.gettext("<npcname> evades the stretched arm!"),
      type = msg_type,
    })
    target:on_dodge(monster, monster:get_type():obj().melee_skill * 2)
    -- It takes some time to retract the arm.
    monster:mod_moves(-150)
    return true
  end

  local part = target:get_random_body_part(false)
  local damage = monster:strike_part({
    target = target,
    part = part,
    type = DamageType.DT_STAB,
    amount = gapi.rng(5, 10),
    npc_type = MsgType.info,
    hurt = {
      --~ 1$s is monster name, 2$s bodypart in accusative
      player = locale.gettext("The %1$s's arm pierces your %2$s!"),
      --~ 1$s is monster name, 2$s bodypart in accusative
      npc = locale.gettext("The %1$s arm pierces <npcname>'s %2$s!"),
    },
    blocked = {
      player = locale.gettext("The %1$s arm hits your %2$s, but glances off your armor!"),
      npc = locale.gettext("The %1$s hits <npcname>'s %2$s, but glances off armor!"),
    },
  })
  if damage > 0 then target:check_dead_state() end
  target:on_hit(monster, part)
  return true
end

-- From a few tiles away the monster only gathers speed. Farther away it does nothing.
when.LUNGE = { can_act = true, target_within = 4 }
---@param params MonsterAttackParams
function attacks.LUNGE(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  if monster:tiles_to(target) > 1 then
    if not one_in(5) then return false end
    monster:mod_moves(200)
    monster:show_with_target({ target = target, text = locale.gettext("%1$s lunges for %2$s!") })
    return true
  end
  -- No attacking up or down - lunging requires contact
  if not monster:is_adjacent(target, false) then return false end
  monster:mod_moves(-100)
  local dodged = monster:is_evaded({
    target = target,
    player = fill(locale.gettext("The %1$s lunges at you, but you sidestep it!"), monster:name(1)),
    npc = fill(locale.gettext("The %1$s lunges at <npcname>, but they sidestep it!"), monster:name(1)),
  })
  if dodged then return true end
  local part = target:get_random_body_part(false)
  monster:strike_part({
    target = target,
    part = part,
    type = DamageType.DT_BASH,
    amount = gapi.rng(3, 7),
    npc_type = MsgType.warning,
    subject = true,
    hurt = {
      player = locale.gettext("The %1$s lunges at your %2$s, battering it for %3$d damage!"),
      npc = locale.gettext("The %1$s lunges at <npcname>'s %2$s, battering it for %3$d damage!"),
    },
    blocked = {
      player = locale.gettext("The %1$s lunges at your %2$s, but your armor prevents injury!"),
      npc = locale.gettext("The %1$s lunges at <npcname>'s %2$s, but their armor prevents injury!"),
    },
  })
  if one_in(6) then target:add_effect(effect_downed, TimeDuration.from_turns(3)) end
  target:on_hit(monster, part)
  target:check_dead_state()
  return true
end

---A claw reaches a target that is not next to the monster.
---@param target Creature
function Monster:thrust_claw(target)
  self:mod_moves(-150)
  local dodged = self:is_evaded({
    target = target,
    player = fill(locale.gettext("The %s thrusts a claw at you, but you evade it!"), self:name(1)),
    npc = fill(locale.gettext("The %s thrusts a claw at <npcname>, but they evade it!"), self:name(1)),
  })
  if dodged then return end
  local part = target:get_random_body_part(false)
  self:strike_part({
    target = target,
    part = part,
    type = DamageType.DT_CUT,
    amount = gapi.rng(3, 7),
    npc_type = MsgType.warning,
    subject = true,
    hurt = {
      --~ 1$s is bodypart name, 2$d is damage value.
      player = locale.gettext("The %1$s thrusts a claw at your %2$s, slashing it for %3$d damage!"),
      --~ 1$s is bodypart name, 2$d is damage value.
      npc = locale.gettext("The %1$s thrusts a claw at <npcname>'s %2$s, slashing it for %3$d damage!"),
    },
    blocked = {
      player = locale.gettext("The %1$s thrusts a claw at your %2$s, but glances off your armor!"),
      npc = locale.gettext("The %1$s thrusts a claw at <npcname>'s %2$s, but glances off armor!"),
    },
  })
  target:on_hit(self, part)
end

---@param target Creature
function Monster:slash_throat(target)
  self:mod_moves(-100)
  local name = self:name(1)
  local dodged = self:is_evaded({
    target = target,
    player = fill(locale.gettext("The %s slashes at your neck!  You duck!"), name),
    npc = fill(locale.gettext("The %s slashes at <npcname>'s neck!  They duck!"), name),
  })
  if dodged then return end
  local head = part_head:int_id()
  local damage = target:hurt_part({ source = self, part = head, type = DamageType.DT_CUT, amount = gapi.rng(6, 10) })
  if damage > 0 then
    target:add_msg({
      player = fill(
        locale.gettext("The %1$s slashes at your neck, cutting your throat for %2$d damage!"),
        name,
        damage
      ),
      npc = fill(
        locale.gettext("The %1$s slashes at <npcname>'s neck, cutting their throat for %2$d damage!"),
        name,
        damage
      ),
      type = target:choose_msg_type({ avatar = MsgType.bad, other = MsgType.warning }),
    })
    target:add_effect(effect_bleed, TimeDuration.from_minutes(10), part_head)
  else
    local part_name = gapi.body_part_name_accusative(head)
    target:add_msg({
      player = fill(locale.gettext("The %1$s slashes at your %2$s, but glances off your armor!"), name, part_name),
      npc = fill(locale.gettext("The %1$s slashes at <npcname>'s %2$s, but glances off armor!"), name, part_name),
    })
  end
  target:on_hit(self, head)
  target:check_dead_state()
end

when.LONGSWIPE = { friendly = false, target_within = 3 }
---@param params MonsterAttackParams
function attacks.LONGSWIPE(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  local obstacle = monster:find_obstacle_to({ target = target })
  if not obstacle and monster:is_adjacent(target, true) then
    monster:slash_throat(target)
    return true
  end
  -- An attack from afar is only attempted 1/5 of the time.
  if not one_in(5) then return false end
  if not obstacle then
    monster:thrust_claw(target)
    return true
  end
  local name = gapi.get_map():get_obstacle_name_at(obstacle)
  target:add_msg({
    player = fill(locale.gettext("The %1$s thrusts a claw at you, but it bounces off the %2$s!"), monster:name(1), name),
    npc = fill(locale.gettext("The %1$s thrusts a claw at <npcname>, but it bounces off the %2$s!"), monster:name(1), name),
  })
  monster:mod_moves(-150)
  return true
end

---The monster grows out of the corpse of its victim.
---@param victim { pos: TripointBubMs, name: string }
function Monster:emerge_from(victim)
  local old_name = self:name(1)
  local seen_before = self:is_seen()
  self:set_upgrade_time(0)
  self:try_upgrade(false)
  self:set_pos_ms(victim.pos)
  local seen_after = self:is_seen()
  local text
  if seen_before and seen_after then
    text = fill(
      locale.gettext("The %1$s burrows within %2$s corpse and a %3$s emerges from the remains!"),
      old_name,
      victim.name,
      self:name(1)
    )
  elseif seen_before then
    text = fill(locale.gettext("The %1$s burrows within %2$s corpse!"), old_name, victim.name)
  elseif seen_after then
    text = fill(locale.gettext("A %1$s emerges from %2$s corpse!"), self:name(1), victim.name)
  end
  if text then gapi.add_msg(MsgType.warning, text) end
end

when.EVOLVE_KILL_STRIKE = { can_act = true, target_adjacent = true }
---@param params MonsterAttackParams
function attacks.EVOLVE_KILL_STRIKE(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  monster:mod_moves(-100)
  local dodged = monster:is_evaded({
    target = target,
    player = fill(locale.gettext("The %s lunges at you, but you dodge!"), monster:name(1)),
    npc = fill(locale.gettext("The %s lunges at <npcname>, but they dodge!"), monster:name(1)),
    type = target:choose_msg_type({ avatar = MsgType.warning, other = MsgType.info }),
    reflex = true,
  })
  if dodged then return true end

  local victim = { pos = target:get_pos_ms(), name = target:disp_name(false, false) }
  local kind = monster:get_type():obj()
  local blow = DamageInstance.new()
  for _, unit in ipairs(kind.melee_damage.damage_units) do
    blow:add(unit)
  end
  blow:mult_damage(1.33, false)
  blow:add_damage(DamageType.DT_STAB, common.dice({ count = kind.melee_dice, sides = kind.melee_sides }), gapi.rng(5, 15), 1, 0.5)
  local damage = target:deal_damage(monster, part_torso:int_id(), blow):total_damage()
  if damage <= 0 then
    target:add_msg({
      player = fill(
        locale.gettext("The %1$s attempts to burrow itself into you, but is stopped by your armor!"),
        monster:name(1)
      ),
      npc = fill(locale.gettext("The %1$s slashes at <npcname>'s torso, but is stopped by their armor!"), monster:name(1)),
    })
    return true
  end
  target:add_msg({
    player = fill(locale.gettext("The %1$s impales yor chest for %2$d damage!"), monster:name(1), damage),
    npc = fill(locale.gettext("The %1$s impales <npcname>'s chest for %2$d damage!"), monster:name(1), damage),
    type = target:choose_msg_type({ avatar = MsgType.bad, other = MsgType.warning }),
  })
  if target:is_dead_state() and gapi.is_empty(victim.pos) and target:is_flesh() then monster:emerge_from(victim) end
  return true
end

---Throws the target to the ground after a kick, unless it knows how to stay up.
---@param foe Character
---@return BodyPartTypeIntId the part that was hit last
function Monster:slam(foe)
  local torso = part_torso:int_id()
  ---@param opts { part: BodyPartTypeIntId, amount: integer, text: string }
  ---@return BodyPartTypeIntId
  local function crush(opts)
    foe:add_msg({ player = fill(opts.text, opts.amount), type = MsgType.bad })
    foe:hurt_part({ source = self, part = opts.part, type = DamageType.DT_BASH, amount = opts.amount })
    return opts.part
  end

  local leg = BodyPartTypeId.new(one_in(2) and "leg_l" or "leg_r"):int_id()
  -- Weak kick to start with, knocks you off your footing
  --~ 1$s is the attacker, 2$s is bodypart name in accusative, 3$d is damage value.
  local kick = locale.gettext("The %1$s kicks your %2$s for %3$d damage…")
  local amount = gapi.rng(3, 9)
  foe:add_msg({
    player = fill(kick, self:name(1), gapi.body_part_name_accusative(leg), amount),
    type = MsgType.bad,
  })
  foe:hurt_part({ source = self, part = leg, type = DamageType.DT_BASH, amount = amount })

  -- At this point, Judo or Tentacle Bracing can make this much less painful
  if not foe:is_throw_immune() then
    if foe:is_immune_effect(effect_downed) then return leg end
    local part
    if one_in(4) then
      -- 50% damage buff for the headshot.
      part = crush({
        part = part_head:int_id(),
        amount = gapi.rng(9, 21),
        text = locale.gettext("and slams you, face first, to the ground for %d damage!"),
      })
    else
      part = crush({
        part = torso,
        amount = gapi.rng(6, 18),
        text = locale.gettext("and slams you to the ground for %d damage!"),
      })
    end
    foe:add_effect(effect_downed, TimeDuration.from_turns(3))
    return part
  end
  local weapon = foe:get_weapon()
  if (not weapon or foe:style_has_weapon(weapon:get_type())) and not self:thrown_by_target() then
    -- Saved by the tentacle-bracing! :)
    return crush({ part = torso, amount = gapi.rng(3, 9), text = locale.gettext("and slams you for %d damage!") })
  end
  return leg
end

-- TODO: Allow drop-takedown from above
when.BIO_OP_TAKEDOWN = { can_act = true, target_adjacent = true }
---@param params MonsterAttackParams
function attacks.BIO_OP_TAKEDOWN(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  monster:show_with_target({ target = target, text = locale.gettext("%1$s mechanically grabs at %2$s!") })
  monster:mod_moves(-100)
  if monster:is_dodged_by(target) then return true end
  local foe = target:as_character()
  if foe then
    foe:on_hit(monster, monster:slam(foe))
    foe:check_dead_state()
    return true
  end
  -- Always aim for the torso. Two hits - "leg" and torso
  local amount = gapi.rng(6, 18)
  for _ = 1, 2 do
    target:hurt_part({ source = monster, part = part_torso:int_id(), type = DamageType.DT_BASH, amount = amount })
  end
  target:add_effect(effect_downed, TimeDuration.from_turns(3))
  monster:show_with_target({ target = target, text = locale.gettext("%1$s slams %2$s to the ground!") })
  target:check_dead_state()
  return true
end

when.BIO_OP_IMPALE = { can_act = true, target_adjacent = true }
---@param params MonsterAttackParams
function attacks.BIO_OP_IMPALE(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  monster:show_with_target({ target = target, text = locale.gettext("%1$s mechanically lunges at %2$s!") })
  monster:mod_moves(-100)
  if monster:is_dodged_by(target) then return true end

  -- A critical hit does half more damage and makes the target bleed.
  local critical = one_in(4)
  local amount = critical and gapi.rng(12, 36) or gapi.rng(8, 24)
  local function bleed()
    if critical then target:add_effect(effect_bleed, TimeDuration.from_turns(gapi.rng(75, 125)), part_torso) end
  end
  if target:is_monster() then
    target:hurt_part({ source = monster, part = part_torso:int_id(), type = DamageType.DT_STAB, amount = amount })
    bleed()
    monster:show_with_target({ target = target, text = locale.gettext("%1$s impales %2$s!") })
    target:check_dead_state()
    return true
  end

  local part = target:get_random_body_part(false)
  local part_name = gapi.body_part_name_accusative(part)
  local damage = target:hurt_part({ source = monster, part = part, type = DamageType.DT_STAB, amount = amount })
  target:add_msg({
    player = fill(locale.gettext("The %1$s tries to impale your %2$s…"), monster:name(1), part_name),
    npc = fill(locale.gettext("The %1$s tries to impale <npcname>'s %2$s…"), monster:name(1), part_name),
  })
  if damage > 0 then
    target:add_msg({ player = fill(locale.gettext("and deals %d damage!"), damage), type = MsgType.bad })
    bleed()
  else
    target:add_msg({
      player = locale.gettext("but fails to penetrate your armor!"),
      npc = locale.gettext("but fails to penetrate <npcname>'s armor!"),
    })
  end
  target:on_hit(monster, part)
  target:check_dead_state()
  return true
end

---Whether the monster is strong enough to take the weapon of its target.
---@param foe Character
---@return boolean
function Monster:wins_grip(foe)
  local kind = self:get_type():obj()
  local mine = common.dice({ count = 3, sides = 2 * kind.melee_dice * kind.melee_sides }) + common.dice({ count = 3, sides = kind.melee_skill })
  local theirs = common.dice({ count = 3, sides = 2 * foe:get_str() + foe:get_dex() })
    + common.dice({ count = 3, sides = foe:get_per() })
    + common.dice({ count = 3, sides = foe:get_skill_level(skill_melee) })
  return mine >= theirs
end

-- Works only on someone with a weapon.
when.BIO_OP_DISARM = { can_act = true, target_adjacent = true }
---@param params MonsterAttackParams
function attacks.BIO_OP_DISARM(params)
  local monster = params.monster
  local target = monster:attack_target()
  local foe = target and target:as_character()
  local weapon = foe and foe:get_weapon()
  if not foe or not weapon then return false end
  monster:show_with_target({ target = foe, text = locale.gettext("%1$s mechanically reaches for %2$s!") })
  monster:mod_moves(-100)
  if monster:is_dodged_by(foe) then return true end
  foe:add_msg({
    player = fill(locale.gettext("The zombie grabs your %s…"), weapon:tname(1, true, 0)),
    type = MsgType.bad,
  })
  if not monster:wins_grip(foe) or weapon:has_flag(flag_no_unwield) then
    foe:add_msg({ player = locale.gettext("but you break its grip!"), type = MsgType.good })
    return true
  end
  foe:add_msg({ player = locale.gettext("and throws it to the ground!"), type = MsgType.bad })
  local pos = foe:get_pos_ms()
  local landing = TripointBubMs.new(pos.x + gapi.rng(-1, 1), pos.y + gapi.rng(-1, 1), pos.z)
  gapi.get_map():add_item(landing, weapon:detach())
  return true
end

-- One of the three moves by chance. There is nothing to take from someone without a weapon.
when.BIO_OP_BIOJUTSU = { can_act = true, target_adjacent = true }
---@param params MonsterAttackParams
function attacks.BIO_OP_BIOJUTSU(params)
  local target = params.monster:attack_target()
  if not target then return false end
  local foe = target:as_character()
  local moves = { attacks.BIO_OP_TAKEDOWN, attacks.BIO_OP_IMPALE }
  if not foe or foe:is_armed() then table.insert(moves, attacks.BIO_OP_DISARM) end
  local move = assert(moves[gapi.rng(1, #moves)])
  move(params)
  return true
end

return common.with_conditions(attacks, when)
