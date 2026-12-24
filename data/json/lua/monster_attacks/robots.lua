-- Special attacks of robots, and of those who fight with a tazer.

require("lua/monster_attacks/methods")
local common = require("lua/monster_attacks/common")
local one_in, fill = common.one_in, common.fill

local bio_uncanny_dodge = BionicDataId.new("bio_uncanny_dodge")
local effect_assisted = EffectTypeId.new("assisted")
local effect_countdown = EffectTypeId.new("countdown")
local effect_drone_marker = EffectTypeId.new("drone_marker")
local effect_eyebot_depleted = EffectTypeId.new("eyebot_depleted")
local effect_got_checked = EffectTypeId.new("got_checked")
local effect_laserlocked = EffectTypeId.new("laserlocked")
local effect_targeted = EffectTypeId.new("targeted")
local flag_no_unwield = JsonFlagId.new("NO_UNWIELD")
local item_badge_doctor = ItypeId.new("badge_doctor")
local item_handcuffs = ItypeId.new("e_handcuffs")
local item_manhack = ItypeId.new("bot_manhack")
local mon_manhack = MonsterTypeId.new("mon_manhack")
local trait_churl = MutationBranchId.new("PROF_CHURL")

local attacks = {}
---@type table<string, MonsterAttackConditions>
local when = {}

---@return boolean
function Character:is_handcuffed()
  local weapon = self:get_weapon()
  return weapon ~= nil and weapon:get_type() == item_handcuffs
end

---Shocks the target, which can dodge it.
---@param target Creature
function Monster:taze(target)
  self:mod_moves(-200)
  if target:uncanny_dodge() then return end
  local name = self:name(1)
  if self:dodge_check(target) then
    target:add_msg({
      player = fill(locale.gettext("The %s tries to shock you, but you dodge."), name),
      npc = fill(locale.gettext("The %s tries to shock <npcname>, but they dodge."), name),
    })
    return
  end
  local part = target:get_random_body_part(false)
  local damage =
    target:hurt_part({ source = self, part = part, type = DamageType.DT_ELECTRIC, amount = gapi.rng(1, 5) })
  if damage == 0 then
    target:add_msg({
      player = fill(locale.gettext("The %s unsuccessfully attempts to shock you."), name),
      npc = fill(locale.gettext("The %s unsuccessfully attempts to shock <npcname>."), name),
    })
    return
  end
  local friend = target:attitude_to(gapi.get_avatar()) == Attitude.Friendly
  target:add_msg({
    type = friend and MsgType.bad or MsgType.neutral,
    player = fill(locale.gettext("The %s shocks you!"), name),
    npc = fill(locale.gettext("The %s shocks <npcname>!"), name),
  })
  target:check_dead_state()
end

when.TAZER = { armed = true, target_adjacent = true }
---@param params MonsterAttackParams
function attacks.TAZER(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  monster:taze(target)
  return true
end

---Fires a beam that irradiates the avatar, and may mutate them.
---@param you Avatar
function Monster:fire_radiation_beam(you)
  self:mod_moves(-400)
  if self:is_seen() then
    -- TODO: mutate() doesn't like non-players right now
    gapi.add_msg(
      MsgType.bad,
      fill(
        locale.gettext("%1$s fires a shimmering beam towards %2$s!"),
        self:disp_name(false, true),
        you:disp_name(false, false)
      )
    )
  end
  if you:uncanny_dodge() then return end

  -- (1) Always fail to dodge 1 in dodge times.
  -- (2) If okay, dodge if dodge > difficulty.
  -- (3) Otherwise, fail 1 in (difficulty - dodge) times.
  local difficulty = 16
  local dodge = common.whole(you:get_dodge())
  if not one_in(dodge) and (dodge > difficulty or dodge > gapi.rng(0, difficulty)) then
    you:add_msg({ player = locale.gettext("You dodge the beam!") })
  elseif not you:irradiate(gapi.rng(20, 50), false) then
    you:add_msg({ type = MsgType.good, player = locale.gettext("Your armor protects you from the radiation!") })
  elseif one_in(6) then
    you:mutate()
  else
    you:add_msg({ type = MsgType.bad, player = locale.gettext("You get pins and needles all over.") })
  end
end

---@param free TripointBubMs[]
function Monster:release_manhack(free)
  self:mod_moves(-200)
  self:set_ammo(item_manhack, (self:get_ammo(item_manhack) or 0) - 1)
  self:show({ text = locale.gettext("A manhack flies out of one of the holes on the %s!"), type = MsgType.warning })
  local pos = free[gapi.rng(1, #free)]
  if pos then self:raise_ally({ id = mon_manhack, pos = pos }) end
end

---@param free TripointBubMs[]
function Monster:leak_acid(free)
  self:mod_moves(-100)
  self:show({ text = locale.gettext("The %s shudders, and some sort of caustic fluid leaks from a its damaged shell!"), type = MsgType.warning })
  local acid = FieldTypeId.new("fd_acid"):int_id()
  for _, p in ipairs(free) do
    gapi.get_map():add_field_at(p, acid, 3, TimeDuration.from_turns(0))
  end
end

function Monster:posture()
  local lines = {
    locale.gettext("The %s shudders, letting out an eery metallic whining noise!"),
    locale.gettext("The %s scratches its long legs along the floor, shooting sparks."),
    locale.gettext("The %s bleeps inquiringly and focuses a red camera-eye on you."),
    locale.gettext("The %s's combat arms crackle with electricity."),
  }
  local i = gapi.rng(1, #lines)
  -- Only the electricity takes time.
  if i == #lines then self:mod_moves(-80) end
  local line = lines[i]
  if line then self:show({ text = line, type = MsgType.warning }) end
end

-- I said SCIENCE again!
when.SCIENCE = { can_act = true, target_within = 5 }
---@param params MonsterAttackParams
function attacks.SCIENCE(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  local dist = monster:tiles_to(target)
  local free = monster:find_free_tiles()

  local choices = {}
  if dist == 1 then table.insert(choices, function() monster:taze(target) end) end
  -- TODO: mutate() mutates NPCs, but says that it mutated the player
  local you = target:as_avatar()
  if you and dist <= 2 then table.insert(choices, function() monster:fire_radiation_beam(you) end) end
  if #free > 0 then
    if (monster:get_ammo(item_manhack) or 0) > 0 then table.insert(choices, function() monster:release_manhack(free) end) end
    table.insert(choices, function() monster:leak_acid(free) end)
  end
  table.insert(choices, function() monster:posture() end)
  choices[gapi.rng(1, #choices)]()
  return true
end

---The nearest person that the nurse sees and can walk to.
---@return Character?
function Monster:find_nearest_person()
  local pos = self:get_pos_ms()
  local map = gapi.get_map()
  local patient, nearest
  for _, critter in ipairs(map:get_creatures_in_radius(pos, 6)) do
    local who = critter:as_character()
    if who and self:sees(who) then
      local at = who:get_pos_ms()
      local dist = common.tile_distance(pos, at)
      if
        (not nearest or dist < nearest)
        and map:clear_path({ from = pos, to = at, range = 10, cost_min = 0, cost_max = 100 })
      then
        patient, nearest = who, dist
      end
    end
  end
  return patient
end

---@param params MonsterAttackParams
function attacks.CHECK_UP(params)
  local monster = params.monster
  local patient = monster:find_nearest_person()
  if not patient then return false end
  local function say(text) monster:make_sound({ volume = "60 dB", category = "electronic_speech", text = text }) end
  -- First we offer the check up, then we wait for the player to come close
  if not monster:has_effect(effect_countdown) then
    say(
      locale.gettext(
        'a soft robotic voice say, "Come here and stand still for a few minutes, I\'ll give you a check-up."'
      )
    )
    monster:add_effect(effect_countdown, TimeDuration.from_minutes(30))
  elseif monster:tiles_to(patient) > 1 then
    -- Giving them some encouragement
    say(locale.gettext("a soft robotic voice say, \"Come on.  I don't bite, I promise it won't hurt one bit.\""))
  else
    say(locale.gettext('a soft robotic voice say, "Here we go.  Just hold still."'))
    if patient:is_avatar() then gapi.add_msg(MsgType.good, locale.gettext("You get a medical check-up.")) end
    patient:add_effect(effect_got_checked, TimeDuration.from_turns(10))
    monster:remove_effect(effect_countdown)
  end
  return true
end

---@param params MonsterAttackParams
function attacks.ASSIST(params)
  local monster = params.monster
  if monster:is_seen() and one_in(100) then
    gapi.add_msg(MsgType.info, fill(locale.gettext("The %s is scanning its surroundings."), monster:name(1)))
  end
  local doctor = monster:find_nearest_person()
  if not doctor then return false end
  if not doctor:is_wearing(item_badge_doctor) and monster:attitude_to(doctor) ~= Attitude.Friendly then return false end
  local text = locale.gettext('a soft robotic voice say, "Welcome doctor %s.  I\'ll be your assistant today."')
  monster:make_sound({ volume = "60 dB", category = "electronic_speech", text = fill(text, ch_names.generate(doctor.male)) })
  doctor:add_effect(effect_assisted, TimeDuration.from_turns(20), BodyPartTypeId.NULL_ID(), 12)
  return true
end

---What a police eyebot does when it meets each kind of officer who wears the badge of the job.
---It leaves one time in `leaves`, and otherwise stays to watch. Without `stay` it always leaves.
---@return { trait: string, badge: string, leaves: integer?, bye: string, stay: string?, aside: string? }[]
local function officers()
  local human_officer = locale.gettext("The %s flashes a LED and departs.  Human officer on scene.")
  local responding = locale.gettext("The %s acknowledges you as an officer responding, but hangs around to watch.")
  local obsolete = locale.gettext("Probably some now-obsolete Internal Affairs subroutine…")
  return {
    {
      trait = "PROF_POLICE",
      badge = "badge_deputy",
      leaves = 3,
      bye = human_officer,
      stay = responding,
      aside = obsolete,
    },
    {
      trait = "PROF_PD_DET",
      badge = "badge_detective",
      leaves = 4,
      bye = human_officer,
      stay = responding,
      aside = locale.gettext("Ops used to do that in case you needed backup…"),
    },
    {
      trait = "PROF_SWAT",
      badge = "badge_swat",
      leaves = 3,
      bye = locale.gettext("The %s flashes a LED and departs.  SWAT's working the area."),
      stay = locale.gettext("The %s acknowledges you as SWAT onsite, but hangs around to watch."),
      aside = obsolete,
    },
    {
      trait = "PROF_CYBERCO",
      badge = "badge_cybercop",
      leaves = 3,
      bye = locale.gettext("The %s winks a LED and departs.  One machine to another?"),
      stay = responding,
      aside = locale.gettext("Apparently yours aren't the only systems kept alive post-apocalypse."),
    },
    {
      trait = "PROF_FED",
      badge = "badge_marshal",
      bye = locale.gettext("The %s flashes a LED and departs.  The Feds got this."),
    },
  }
end

---A friendly robot marks the hostile monsters that it sees.
function Monster:mark_enemies()
  if self:is_seen() then
    gapi.add_msg(MsgType.good, fill(locale.gettext("The %s scans the surrounding area."), self:name(1)))
  end
  local targets = gapi.get_monsters_if({
    within = { pos = self:get_pos_ms(), range = 25 },
    sees = { self },
    hostile_to = { gapi.get_avatar() },
  })
  for _, target in ipairs(targets) do
    target:add_effect(effect_drone_marker, TimeDuration.from_turns(gapi.rng(15, 30)))
  end
end

---A police eyebot takes a picture of the avatar and calls for backup.
function Monster:report_citizen()
  local you = gapi.get_avatar()
  local type_id = self:get_type():str()
  self:mod_moves(-150)
  gapi.add_msg(MsgType.warning, fill(locale.gettext("The %s takes your picture!"), self:name(1)))
  -- TODO: Make the player known to the faction
  local name = locale.gettext("…database connection lost!")
  if one_in(6) then
    name = ch_names.generate(you.male)
  elseif one_in(3) then
    name = you.name
  end
  local function shout(text)
    self:make_sound({ volume = "80 dB", category = "alert", text = text, id = "shout", variant = type_id })
  end
  shout(fill(locale.gettext('a robotic voice boom, "Citizen %s!"'), name))
  local weapon = you:get_weapon()
  if weapon and weapon:is_gun() then
    shout(locale.gettext('"Drop your gun! Now!"'))
  elseif weapon then
    shout(locale.gettext('"Drop your weapon! Now!"'))
  end
  local speech = gapi.get_speech(type_id)
  self:make_sound({ volume = speech.volume, category = "alert", text = speech.text, id = "speech", variant = type_id })
  gapi.add_timed_event({
    type = "robot_attack",
    delay = TimeDuration.from_turns(gapi.rng(15, 30)),
    pos = you:global_sm_location(),
  })
  self:add_effect(effect_eyebot_depleted, TimeDuration.from_turns(1))
end

---@param params MonsterAttackParams
function attacks.PHOTOGRAPH(params)
  local monster = params.monster
  if monster.friendly ~= 0 then
    monster:mark_enemies()
    return true
  end
  -- Non-friendly bots only do something interesting if they're a police bot
  -- TODO: possibly allow non-friendly military bots to alert other bots to the player's position?
  if not monster:has_flag(MonsterFlag.POLICE_EYEBOT) then return false end
  local you = gapi.get_avatar()
  -- We're either too far away from the player, or we already summoned backup
  if not monster:has_in_reach({ target = you, range = 6 }) or monster:has_effect(effect_eyebot_depleted) then return false end

  -- Badges should NOT be swappable between roles.
  for _, officer in ipairs(officers()) do
    if you:has_trait(MutationBranchId.new(officer.trait)) and you:is_wearing(ItypeId.new(officer.badge)) then
      local stay = officer.stay
      if not stay or one_in(officer.leaves or 1) then
        gapi.add_msg(MsgType.info, fill(officer.bye, monster:name(1)))
        monster:vanish()
        return false
      end
      gapi.add_msg(MsgType.info, fill(stay, monster:name(1)))
      gapi.add_msg(MsgType.info, officer.aside)
      return true
    end
  end
  -- Ignore arrested suspects.
  if you:is_handcuffed() then return false end
  monster:report_citizen()
  return true
end

when.COPBOT = { has_target = true }
---@param params MonsterAttackParams
function attacks.COPBOT(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  -- TODO: Make it recognize zeds as human, but ignore animals
  local foe = target:as_character()
  local cuffed = foe ~= nil and foe:is_handcuffed()
  -- Taze first, then ask questions (simplifies later checks for non-humans)
  if not cuffed and monster:is_adjacent(target, true) then
    monster:taze(target)
    return true
  end

  if not foe or monster:tiles_to(foe) > 2 or not monster:sees(foe) then
    if not one_in(3) then
      monster:make_sound({
        volume = "100 dB",
        category = "alert",
        text = locale.gettext("a police siren, whoop WHOOP"),
        id = "environment",
        variant = "police_siren",
      })
      return true
    end
    local text = locale.gettext('a robotic voice boom, "Come out with your hands up!"')
    if foe and monster:sees(foe) then
      if foe:is_unarmed() then
        text = locale.gettext('a robotic voice boom, "Citizen, Halt!"')
      elseif cuffed then
        return true
      else
        text = locale.gettext('a robotic voice boom, "Please put down your weapon."')
      end
    end
    monster:make_sound({ volume = "80 dB", category = "alert", text = text, id = "speech", variant = monster:get_type():str() })
    return true
  end

  -- If cuffed don't attack the player, unless the bot is damaged
  -- presumably because of the player's actions
  monster.anger = monster:get_hp() == monster:get_hp_max() and 1 or monster:get_type():obj().agro
  return true
end

---@class RobotWeapon
---@field gun string
---@field ammo string
---@field max_ammo integer more than this is a mistake in the monster data
---@field stats { strength: integer, dexterity: integer, intelligence: integer, perception: integer }
---@field skills table<string, integer>
---@field warn fun(monster: Monster, target: Creature): boolean gives a new target time to get behind cover, and returns whether it did
---@field empty { volume: string, text: string }[] the sounds without ammo
---@field fires string
---@field keeps_aim boolean whether the avatar gets no new warning right after a shot

---The rifle of a robot, which beeps at the avatar before it shoots.
---@return RobotWeapon
local function rifle()
  return {
    gun = "m4a1",
    ammo = "556",
    max_ammo = 3000,
    stats = { strength = 16, dexterity = 10, intelligence = 8, perception = 12 },
    skills = { gun = 6, rifle = 8 },
    warn = function(monster, target)
      if not target:is_avatar() then return false end
      monster:make_sound({ volume = "60 dB", category = "alarm", text = locale.gettext("beep-beep."), id = "misc", variant = "beep" })
      monster:add_effect(effect_targeted, TimeDuration.from_turns(8))
      monster:mod_moves(-100)
      return true
    end,
    empty = {
      { volume = "50 dB", text = locale.gettext("a chk!") },
      { volume = "60 dB", text = locale.gettext("boop!") },
    },
    fires = locale.gettext("The %s opens up with its rifle!"),
    keeps_aim = true,
  }
end

---@return RobotWeapon
local function grenade_launcher()
  return {
    gun = "mgl",
    ammo = "40x46mm_m433",
    max_ammo = 200,
    stats = { strength = 16, dexterity = 10, intelligence = 8, perception = 12 },
    skills = { gun = 6, launcher = 8 },
    warn = function(monster, target)
      if not target:is_avatar() then return false end
      --~ Potential grenading detected.
      local text = locale.gettext("Those laser dots don't seem very friendly…")
      --~ Potential grenading detected.
      if gapi.get_avatar():has_trait(trait_churl) then text = locale.gettext("Thee eye o dat divil be upon me!") end
      gapi.add_msg(MsgType.warning, text)
      -- Effect removed in game.cpp, duration doesn't much matter
      target:add_effect(effect_laserlocked, TimeDuration.from_turns(3))
      monster:make_sound({
        volume = "60 dB",
        category = "electronic_speech",
        text = locale.gettext("Targeting."),
        id = "speech",
        variant = monster:get_type():str(),
      })
      monster:add_effect(effect_targeted, TimeDuration.from_turns(5))
      monster:mod_moves(-150)
      return true
    end,
    empty = {
      { volume = "60 dB", text = locale.gettext("a chk!") },
      { volume = "60 dB", text = locale.gettext("boop!") },
    },
    fires = locale.gettext("The %s's grenade launcher fires!"),
    keeps_aim = true,
  }
end

---@return RobotWeapon
local function missile_tube()
  return {
    gun = "atgm_launcher",
    ammo = "atgm_heat",
    max_ammo = 4,
    stats = { strength = 12, dexterity = 8, intelligence = 8, perception = 8 },
    skills = { gun = 1, launcher = 1 },
    warn = function(monster, target)
      --~ There will be a ATGM HEAT sent at high speed to your location next turn.
      target:add_msg({
        type = MsgType.warning,
        player = locale.gettext("You're not sure why you've got a laser dot on you…"),
      })
      --~ Sound of a atgm tube uncovering swiveling into place
      monster:make_sound({
        volume = "75 dB",
        category = "combat",
        text = locale.gettext("whirrrrrclick."),
        id = "misc",
        variant = "servomotor",
      })
      monster:add_effect(effect_targeted, TimeDuration.from_minutes(1))
      target:add_effect(effect_laserlocked, TimeDuration.from_minutes(1))
      monster:mod_moves(-200)
      return true
    end,
    empty = {
      { volume = "50 dB", text = locale.gettext("a chk!") },
      { volume = "60 dB", text = locale.gettext("clank!") },
    },
    fires = locale.gettext("The %s's ATGM tube fires!"),
    keeps_aim = false,
  }
end

---@param opts { target: Creature, weapon: RobotWeapon }
function Monster:shoot_weapon(opts)
  local target, weapon = opts.target, opts.weapon
  local ammo = ItypeId.new(weapon.ammo)
  local charges = self:get_ammo(ammo) or 0
  if charges > weapon.max_ammo then
    gdebug.debugmsg(string.format("Generated too much ammo (%d) for %s: %s", charges, self:name(1), weapon.gun))
    charges = weapon.max_ammo
    self:set_ammo(ammo, charges)
  end
  if not self:has_effect(effect_targeted) and weapon.warn(self, target) then return end
  self:mod_moves(-150)
  if charges <= 0 then
    for i, noise in ipairs(weapon.empty) do
      if one_in(i + 2) then
        self:make_sound({ volume = noise.volume, category = "combat", text = noise.text, id = "fire_gun", variant = "empty" })
        break
      end
    end
    return
  end
  self:show({ text = weapon.fires, type = MsgType.warning })
  self:fire_gun({
    target = target:get_pos_ms(),
    gun = ItypeId.new(weapon.gun),
    ammo = ammo,
    strength = weapon.stats.strength,
    dexterity = weapon.stats.dexterity,
    intelligence = weapon.stats.intelligence,
    perception = weapon.stats.perception,
    skills = weapon.skills,
  })
  if weapon.keeps_aim and target:is_avatar() then self:add_effect(effect_targeted, TimeDuration.from_turns(3)) end
end

---The attack target of a hostile robot. A friendly one looks for one itself, and warns the avatar in its way.
---@param opts { range: integer, trail: boolean } `trail` if the projectile leaves a dangerous one
---@return Creature?
function Monster:pick_target(opts)
  if self.friendly == 0 then return self:attack_target() end
  local found = self:find_hostile_target(opts)
  if not found.target and found.blocked > 0 and self:is_seen() then
    -- because that stupid oaf was in the way!
    local text = locale.vgettext(
      "Pointed in your direction, the %s emits an IFF warning beep.",
      "Pointed in your direction, the %s emits %d annoyed sounding beeps.",
      found.blocked
    )
    gapi.add_msg(MsgType.warning, fill(text, self:name(1), found.blocked))
  end
  return found.target
end

---The heaviest weapon that the robot thinks this target is worth.
---@param opts { target: Creature, rating: number }
---@return integer
function Monster:get_weapon_cap(opts)
  local target = opts.target
  local cap = common.whole(opts.rating)
  -- Their attitude to us and not ours to them, so that bobcats won't get gunned down
  -- Only monster-types for now - assuming humans are smart enough not to make it obvious
  -- Unless damaged - then everything is hostile
  if self:get_hp() <= self:get_hp_max() or (target:is_monster() and target:attitude_to(self) == Attitude.Hostile) then
    cap = cap + 2
  end
  return cap
end

-- Tazer, M4 or MGL
when.CHICKENBOT = { armed = true }
---@param params MonsterAttackParams
function attacks.CHICKENBOT(params)
  local monster = params.monster
  -- Chickenbot uses M4 and 40mm grenades - bullets don't leave trail
  local target = monster:pick_target({ range = 38, trail = false })
  if not target then return false end
  local you = gapi.get_avatar()
  local dist = monster:tiles_to(target)
  local mode
  if dist == 1 and one_in(2) then
    -- Use tazer at point-blank range, and even then, not continuously.
    mode = 1
  elseif
    -- Avoid shooting near player if we're friendly.
    (monster.friendly == 0 or target:tiles_to(you) >= 6)
    -- Only use at long range, unless player is in a vehicle, then tolerate closer targeting.
    and (dist >= 12 or (you.in_vehicle and dist >= 6))
  then
    mode = 3
  elseif dist >= 4 then
    -- Don't use machine gun at very close range, under the assumption that targets at that range can dodge?
    mode = 2
  else
    return false
  end
  mode = math.min(mode, monster:get_weapon_cap({ target = target, rating = target:power_rating() - 1 }))
  -- Weak stuff, shouldn't bother with
  if mode < 0 then return false end
  if mode <= 1 then
    -- If we downgraded to taze, but are out of range, don't act.
    if dist <= 1 then monster:taze(target) end
  elseif mode == 2 then
    if dist <= 20 then monster:shoot_weapon({ target = target, weapon = rifle() }) end
  elseif dist <= 38 then
    monster:shoot_weapon({ target = target, weapon = grenade_launcher() })
  end
  return true
end

-- M4, MGL or ATGM
when.MULTI_ROBOT = { armed = true }
---@param params MonsterAttackParams
function attacks.MULTI_ROBOT(params)
  local monster = params.monster
  local target = monster:pick_target({ range = 48, trail = true })
  if not target then return false end
  local dist = monster:tiles_to(target)
  local you = target:as_avatar()
  local cap = monster:get_weapon_cap({ target = target, rating = target:power_rating() })
  if dist <= 15 then
    if cap < 1 then return false end
    monster:shoot_weapon({ target = target, weapon = rifle() })
  elseif dist <= 30 then
    -- A target not worth a grenade is too far for the rifle.
    if cap < 1 then return false end
    if cap >= 2 then monster:shoot_weapon({ target = target, weapon = grenade_launcher() }) end
  elseif dist < 50 and ((you and you.in_vehicle) or monster.friendly ~= 0 or cap > 4) then
    -- Primary only kicks in if you're in a vehicle or are big enough to be mistaken for one.
    -- Or if you've hacked it so the turret's on your side.  ;-)
    monster:shoot_weapon({ target = target, weapon = missile_tube() })
  else
    return false
  end
  return true
end

---@param params MonsterAttackParams
function attacks.GENERATOR(params)
  local monster = params.monster
  monster:make_sound({ volume = "90 dB", category = "activity", text = "hmmmm" })
  if gapi.once_every(TimeDuration.from_minutes(1)) and monster:get_hp() < monster:get_hp_max() then monster:heal(1, false) end
  return true
end

---@param opts { volume: string, text: string }
function Monster:speak(opts)
  self:make_sound({
    volume = opts.volume,
    category = "electronic_speech",
    text = opts.text,
    id = "speech",
    variant = self:get_type():str(),
  })
end

---@param opts { field: string, radius: integer }
function Monster:release_gas(opts)
  gapi.get_map():spread_field({
    pos = self:get_pos_ms(),
    radius = opts.radius,
    field = FieldTypeId.new(opts.field):int_id(),
    min = 1,
    max = 3,
    walkable_within = 3,
  })
end

---Whether the avatar gets out of the handcuffs before they close.
---@return boolean
function Character:slips_cuffs()
  local trigger = bio_uncanny_dodge:obj().power_trigger
  local by_reflex = self:has_active_bionic(bio_uncanny_dodge) and self:get_power_level() > trigger and not one_in(3)
  local by_dexterity = self.dex_cur > 13 and not one_in(self.dex_cur - 11)
  if by_reflex then self:mod_power_level(Energy.from_joule(-trigger:to_joule())) end
  return by_reflex or by_dexterity
end

---@param you Avatar
function Monster:arrest(you)
  self.anger = 0
  local pos = you:get_pos_ms()
  local cuffs = you:create_item(item_handcuffs, item_handcuffs:obj():maximum_charges())
  cuffs:set_age(gapi.current_turn() - gapi.start_of_cataclysm())
  cuffs:activate()
  cuffs:set_var_num("HANDCUFFS_X", pos.x)
  cuffs:set_var_num("HANDCUFFS_Y", pos.y)
  if you:slips_cuffs() then
    gapi.add_msg(
      MsgType.good,
      locale.gettext(
        "You deftly slip out of the handcuffs just as the robot closes them.  The robot didn't seem to notice!"
      )
    )
  else
    cuffs:set_flag(flag_no_unwield)
    you:wield(cuffs)
    you:mod_moves(-300)
    gapi.add_msg(locale.gettext("The robot puts handcuffs on you."))
  end
  -- One sound with a long text, rather than a whole bunch of sounds in sequence.
  self:speak({
    volume = "60 dB",
    text = locale.gettext(
      "You are under arrest, citizen.  You have the right to remain silent.  If you do not remain silent, anything you say may be used against you in a court of law. You have the right to an attorney.  If you cannot afford an attorney, one will be provided at no cost to you.  You may have your attorney present during any questioning. If you do not understand these rights, an officer will explain them in greater detail when taking you into custody. Do not attempt to flee or to remove the handcuffs, citizen.  That can be dangerous to your health."
    ),
  })
  self:mod_moves(-300)
end

---Lets the player choose how to answer the riotbot.
---@return "arrest" | "resist" | "trick" | nil
function Character:answer_arrest()
  local options = {
    { answer = "arrest", key = "a", text = locale.gettext("Allow yourself to be arrested.") },
    { answer = "resist", key = "r", text = locale.gettext("Resist arrest!") },
  }
  if self.int_cur > 12 or (self.int_cur > 10 and not one_in(self.int_cur - 8)) then
    table.insert(options, { answer = "trick", key = "t", text = locale.gettext("Feign death.") })
  end
  local menu = UiList.new()
  menu:allow_cancel(false)
  menu:text(locale.gettext("The riotbot orders you to present your hands and be cuffed."))
  for i, option in ipairs(options) do
    menu:add(i, option.text)
    assert(menu.entries[i]):set_hotkey(option.key)
  end
  local chosen = options[menu:query()]
  return chosen and chosen.answer
end

---@param you Avatar
function Monster:confront(you)
  self:speak({
    volume = "70 dB",
    text = locale.gettext("Please stay in place, citizen, do not make any movements!"),
  })
  -- We need to come closer and arrest.
  if not self:is_adjacent(you, false) then return end
  -- Strain the atmosphere, forcing the player to wait. Let the player feel the power of law!
  if not one_in(10) then
    gapi.add_msg(locale.gettext("The robot carefully scans you."))
    return
  end

  local answer = you:answer_arrest()
  if answer == "arrest" then
    self:arrest(you)
    return
  end
  if answer == "trick" then
    if not one_in(you.int_cur - 10) then
      gapi.add_msg(
        MsgType.good,
        locale.gettext(
          "You fall to the ground and feign a sudden convulsive attack.  Though you're obviously still alive, the riotbot cannot tell the difference between your 'attack' and a potentially fatal medical condition.  It backs off, signaling for medical help."
        )
      )
      self:mod_moves(-300)
      self.anger = -gapi.rng(0, 50)
      return
    end
    gapi.add_msg(MsgType.bad, locale.gettext("Your awkward movements do not fool the riotbot."))
    you:mod_moves(-100)
  end
  if answer then
    gapi.add_msg(MsgType.bad, locale.gettext("The robot sprays tear gas!"))
    self:mod_moves(-200)
    self:release_gas({ field = "fd_tear_gas", radius = 2 })
  end
end

---A flash that blinds whoever stands in its way.
---@param target Creature
function Monster:flash(target)
  self:mod_moves(-50)
  -- A precautionary shot scatters. A damaged robot aims.
  local scatter = self:tiles_to(target) // 4 + 1
  if self:get_hp() < self:get_hp_max() then scatter = 1 end
  local function offset() return gapi.rng(0, scatter) - gapi.rng(0, scatter) end
  local to = target:get_pos_ms()
  local dest = TripointBubMs.new(to.x + offset(), to.y + offset(), to.z)
  --~ Sound of a riotbot using its blinding flash
  self:make_sound({ volume = "50 dB", category = "combat", text = locale.gettext("fzzzzzt"), id = "misc", variant = "flash" })
  local map = gapi.get_map()
  local dazzling = FieldTypeId.new("fd_dazzling"):int_id()
  local last = self:get_pos_ms()
  for _, p in ipairs(gapi.line_to(last, dest, 0)) do
    if not map:is_transparent(p) or map:is_obscured_by_vehicle(last, p) then break end
    map:add_field_at(p, dazzling, 1, TimeDuration.from_turns(0))
    last = p
  end
end

when.RIOTBOT = { has_target = true }
---@param params MonsterAttackParams
function attacks.RIOTBOT(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  if gapi.once_every(TimeDuration.from_minutes(1)) then monster:release_gas({ field = "fd_relax_gas", radius = 4 }) end

  -- Already arrested? And yes, someone without hands is not going to be arrested.
  local foe = target:as_character()
  if foe and (foe:is_handcuffed() or not foe:has_two_arms()) then
    monster.anger = 0
    if gapi.once_every(TimeDuration.from_turns(25)) then
      monster:speak({
        volume = "70 dB",
        text = locale.gettext("Halt and submit to arrest, citizen!  The police will be here any moment."),
      })
    end
    return true
  end

  local agro = monster:get_type():obj().agro
  if monster.anger < agro then
    monster.anger = monster.anger + common.whole(agro / 20)
    return true
  end

  -- We need empty hands to arrest.
  local you = target:as_avatar()
  if you and not you:is_armed() then
    monster:confront(you)
    return true
  end

  if gapi.once_every(TimeDuration.from_turns(5)) then
    monster:speak({ volume = "80 dB", text = locale.gettext("Empty your hands and hold your position, citizen!") })
  end
  local dist = monster:tiles_to(target)
  if dist > 5 and dist < 18 and one_in(10) then monster:flash(target) end
  return true
end

return common.with_conditions(attacks, when)
