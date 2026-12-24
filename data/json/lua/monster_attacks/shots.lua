-- Special attacks that spit, spray, shoot or burn from a distance.

require("lua/monster_attacks/methods")
local common = require("lua/monster_attacks/common")
local one_in, fill = common.one_in, common.fill

local effect_boomered = EffectTypeId.new("boomered")
local effect_glowing = EffectTypeId.new("glowing")
local effect_onfire = EffectTypeId.new("onfire")
local effect_paralyzepoison = EffectTypeId.new("paralyzepoison")
local part_eyes = BodyPartTypeId.new("eyes")
local part_torso = BodyPartTypeId.new("torso")
local now = TimeDuration.from_turns(0)

local attacks = {}
---@type table<string, MonsterAttackConditions>
local when = {}

---@param pos TripointBubMs
---@return string
local function terrain_name(pos) return gapi.get_map():get_ter_at(pos):obj():name() end

---Leaves a puddle of acid, which gets thinner away from its center.
---@param center TripointBubMs
local function spill_acid(center)
  local map = gapi.get_map()
  local acid = FieldTypeId.new("fd_acid"):int_id()
  for dx = -3, 3 do
    for dy = -3, 3 do
      if (dx == 0 and dy == 0) or (one_in(math.abs(dx)) and one_in(math.abs(dy))) then
        local p = TripointBubMs.new(center.x + dx, center.y + dy, center.z)
        if
          map:is_passable(p) and map:clear_path({ from = p, to = center, range = 6, cost_min = 1, cost_max = 100 })
        then
          map:add_field_at(p, acid, 2, now)
        end
      end
    end
  end
end

when.ACID = { can_act = true, clear_shot = 10 }
---@param params MonsterAttackParams
function attacks.ACID(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  -- It takes a while
  monster:mod_moves(-300)
  monster:make_sound({
    volume = "60 dB",
    category = "combat",
    text = locale.gettext("a spitting noise."),
    id = "misc",
    variant = "spitting",
  })
  local shot = monster:throw_projectile({
    target = target:get_pos_ms(),
    -- Mostly just for momentum
    damage = DamageInstance.new(DamageType.DT_ACID, 5, 0, 1, 1),
    range = 10,
    dispersion = 5400,
    speed = 10,
    effects = { "NO_OVERSHOOT" },
  })
  local map = gapi.get_map()
  if not shot.hit and map:hit_with_acid(shot.pos) and gapi.get_avatar():sees(shot.pos) then
    gapi.add_msg(fill(locale.gettext("A glob of acid hits the %s!"), terrain_name(shot.pos)))
    -- TODO: Allow it to spill on the side it hit from
    if not map:is_passable(shot.pos) then return true end
  end
  spill_acid(shot.pos)
  return true
end

---Sprays bile along the way to the target. Returns whether nothing stopped it.
---@param target Creature
---@return boolean
function Monster:spew_bile(target)
  local map = gapi.get_map()
  local bile = FieldTypeId.new("fd_bile"):int_id()
  -- It takes a while
  self:mod_moves(-250)
  self:show({ text = locale.gettext("The %s spews bile!"), type = MsgType.warning })
  local obstacle = self:find_obstacle_to({
    target = target,
    visit = function(pos) map:add_field_at(pos, bile, 1, now) end,
  })
  if not obstacle then return true end
  map:add_field_at(obstacle, bile, 3, now)
  if gapi.get_avatar():sees(obstacle) then
    gapi.add_msg(fill(locale.gettext("Bile splatters on the %s!"), terrain_name(obstacle)))
  end
  return false
end

---@return boolean
function Creature:fails_to_duck()
  local dodge = self:get_dodge()
  return gapi.rng(0, 10) > dodge or one_in(common.whole(dodge))
end

function Creature:tell_dodge()
  self:add_msg({ player = locale.gettext("You dodge it!"), npc = locale.gettext("<npcname> dodges it!") })
end

when.BOOMER = { can_act = true, target_within = 3 }
---@param params MonsterAttackParams
function attacks.BOOMER(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  local seen = monster:is_seen()
  if not monster:spew_bile(target) or target:uncanny_dodge() then return true end
  if target:fails_to_duck() then
    target:add_env_effect({
      effect = effect_boomered,
      part = part_eyes,
      strength = 3,
      duration = TimeDuration.from_turns(12),
    })
  elseif seen then
    target:tell_dodge()
  end
  target:on_dodge(monster, 5)
  return true
end

when.BOOMER_GLOW = { can_act = true, target_within = 3 }
---@param params MonsterAttackParams
function attacks.BOOMER_GLOW(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  if not monster:spew_bile(target) or target:uncanny_dodge() then return true end
  if not target:fails_to_duck() then
    target:tell_dodge()
    return true
  end
  target:add_env_effect({
    effect = effect_boomered,
    part = part_eyes,
    strength = 5,
    duration = TimeDuration.from_turns(25),
  })
  target:on_dodge(monster, 5)
  -- The limit is rolled again for each splash.
  local splashes = 0
  repeat
    target:add_env_effect({
      effect = effect_glowing,
      part = target:get_random_body_part(false):str_id(),
      strength = 4,
      duration = TimeDuration.from_minutes(4),
    })
    splashes = splashes + 1
  until target:has_effect(effect_glowing) or splashes >= gapi.rng(2, 4)
  return true
end

when.SPIT_SAP = { can_act = true, target_within = 12 }
---@param params MonsterAttackParams
function attacks.SPIT_SAP(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  monster:mod_moves(-150)
  monster:throw_projectile({
    target = target:get_pos_ms(),
    damage = DamageInstance.new(DamageType.DT_ACID, gapi.rng(5, 10), 0, 1, 1),
    range = 12,
    dispersion = 150,
    speed = 10,
    effects = { "APPLY_SAP" },
  })
  return true
end

---Shoots a dart. Returns whether it got through the armor.
---@param opts { target: Creature, damage: DamageInstance, range: integer }
---@return boolean
function Monster:shoot_dart(opts)
  local target = opts.target
  self:mod_moves(-150)
  if target:uncanny_dodge() then
    target:add_msg({
      player = fill(locale.gettext("The %s shoots a dart but you dodge it."), self:name(1)),
      type = MsgType.bad,
    })
    return false
  end
  local shot = self:throw_projectile({
    target = target:get_pos_ms(),
    damage = opts.damage,
    range = opts.range,
    dispersion = 500,
    speed = 10,
    effects = { "NO_OVERSHOOT" },
  })
  local text, msg_type = locale.gettext("The %s shoots a dart but it bounces off your armor."), MsgType.good
  if shot.damage > 0 then
    text, msg_type = locale.gettext("The %s shoots a dart into you!"), MsgType.bad
  elseif shot.missed_by == 1 then
    text = locale.gettext("The %s shoots a dart at you, but misses!")
  end
  target:add_msg({ player = fill(text, self:name(1)), type = msg_type })
  return shot.damage > 0
end

when.GENE_STING = { clear_shot = 7 }
---@param params MonsterAttackParams
function attacks.GENE_STING(params)
  local monster = params.monster
  local target = monster:attack_target()
  local foe = target and target:as_character()
  if not foe then return false end
  local damage = DamageInstance.new(DamageType.DT_STAB, 6, 10, 0.6, 1)
  if monster:shoot_dart({ target = foe, damage = damage, range = 7 }) then foe:irradiate(gapi.rng(100, 300), false) end
  return true
end

when.PARA_STING = { clear_shot = 4 }
---@param params MonsterAttackParams
function attacks.PARA_STING(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  local damage = DamageInstance.new(DamageType.DT_STAB, 6, 8, 0.8, 1)
  if monster:shoot_dart({ target = target, damage = damage, range = 4 }) then
    target:add_msg({ player = locale.gettext("You feel poison enter your body!"), type = MsgType.bad })
    target:add_effect(effect_paralyzepoison, TimeDuration.from_minutes(5))
  end
  return true
end

---Burns the way to the avatar. Returns whether nothing stopped the flame.
---@param you Avatar
---@return boolean
function Monster:burn_way(you)
  local map = gapi.get_map()
  local fire = FieldTypeId.new("fd_fire"):int_id()
  local last = self:get_pos_ms()
  for _, step in ipairs(map:find_clear_path(last, you:get_pos_ms())) do
    local blocked
    if map:is_obstructed_by_vehicle(last, step) then
      local corner = common.corner(last, step)
      if map:hit_with_fire(corner) then blocked = corner end
    end
    if not blocked and map:hit_with_fire(step) then blocked = step end
    if blocked then
      if you:sees(step) then
        gapi.add_msg(fill(locale.gettext("The tongue of flame hits the %s!"), terrain_name(blocked)))
      end
      return false
    end
    map:add_field_at(step, fire, 1, now)
    last = step
  end
  return true
end

-- TODO: handle friendly monsters
when.FLAMETHROWER = { friendly = false, armed = true, avatar_within = 5, sees_avatar = true }
---@param params MonsterAttackParams
function attacks.FLAMETHROWER(params)
  local monster = params.monster
  local you = gapi.get_avatar()
  -- It takes a while
  monster:mod_moves(-500)
  if monster:burn_way(you) and not you:uncanny_dodge() then
    you:add_effect(effect_onfire, TimeDuration.from_turns(8), part_torso)
  end
  return true
end

---Sends a bolt of electricity near the target, where it spreads.
---@param target Creature
function Monster:discharge(target)
  -- It takes a while
  self:mod_moves(-50)
  if self:is_seen() then
    local text = locale.gettext("A bolt of electricity arcs towards %s!")
    local msg_type = target:choose_msg_type({ avatar = MsgType.bad, other = MsgType.neutral })
    gapi.add_msg(msg_type, fill(text, target:disp_name(false, false)))
  end
  local from, to = self:get_pos_ms(), target:get_pos_ms()
  if not gapi.get_avatar():is_deaf() then
    gapi.play_variant_sound("fire_gun", "bio_lightning", gapi.get_heard_volume(from, "95 dB"), true)
  end
  local center =
    TripointBubMs.new(to.x + gapi.rng(-1, 1) + gapi.rng(-1, 1), to.y + gapi.rng(-1, 1) + gapi.rng(-1, 1), to.z)
  local map = gapi.get_map()
  local electricity = FieldTypeId.new("fd_electricity"):int_id()
  for _, p in ipairs(gapi.line_to(from, center, 0)) do
    if not one_in(4) then map:add_field_at(p, electricity, gapi.rng(1, 3), now) end
  end
  map:spread_field({ pos = center, radius = 2, field = electricity, min = 1, max = 3, skip_one_in = 4 })
end

when.SHOCKSTORM = { can_act = true, armed = true, clear_shot = 12 }
---@param params MonsterAttackParams
function attacks.SHOCKSTORM(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  monster:discharge(target)
  return true
end

-- Counts as done even if there is nothing to shoot at, so it has no conditions.
---@param params MonsterAttackParams
function attacks.SHOCKING_REVEAL(params)
  local monster = params.monster
  if not monster:can_act() or monster:is_disarmed() then return true end
  local target = monster:attack_target()
  if not target then return true end
  local way = { from = monster:get_pos_ms(), to = target:get_pos_ms(), range = 12, cost_min = 1, cost_max = 100 }
  if gapi.get_map():clear_path(way) then monster:discharge(target) end
  return true
end

return common.with_conditions(attacks, when)
