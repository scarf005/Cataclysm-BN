-- Special attacks of animals, blobs, the dead and other horrors.

local common = require("lua/monster_attacks/common")
local one_in, distance, fill = common.one_in, common.distance, common.fill

local effect_ai_controlled = EffectTypeId.new("ai_controlled")
local effect_dermatik = EffectTypeId.new("dermatik")
local effect_downed = EffectTypeId.new("downed")
local effect_fearparalyze = EffectTypeId.new("fearparalyze")
local effect_shrieking = EffectTypeId.new("shrieking")
local effect_slimed = EffectTypeId.new("slimed")
local mon_blob = MonsterTypeId.new("mon_blob")
local mon_blob_brain = MonsterTypeId.new("mon_blob_brain")
local mon_blob_large = MonsterTypeId.new("mon_blob_large")
local mon_blob_small = MonsterTypeId.new("mon_blob_small")
local mon_leech_blossom = MonsterTypeId.new("mon_leech_blossom")
local mon_leech_root_drone = MonsterTypeId.new("mon_leech_root_drone")
local mon_leech_root_runner = MonsterTypeId.new("mon_leech_root_runner")
local mon_leech_stalk = MonsterTypeId.new("mon_leech_stalk")
local mon_skeletal_minion = MonsterTypeId.new("mon_zombie_skeltal_minion")
local mon_zombie_dancer = MonsterTypeId.new("mon_zombie_dancer")
local mon_zombie_jackson = MonsterTypeId.new("mon_zombie_jackson")
local skill_melee = SkillId.new("melee")
local skill_unarmed = SkillId.new("unarmed")
local species_blob = SpeciesTypeId.new("BLOB")
local species_leech_plant = SpeciesTypeId.new("LEECH_PLANT")
local species_zombie = SpeciesTypeId.new("ZOMBIE")
local trait_acidblood = MutationBranchId.new("ACIDBLOOD")
local trait_paraimmune = MutationBranchId.new("PARAIMMUNE")
local trait_tail_cattle = MutationBranchId.new("TAIL_CATTLE")

local attacks = {}
---@type table<string, MonsterAttackWhen>
local when = {}

---How hard the target swats at a bug that lands on them.
---@param z Monster
---@param foe Character
---@return integer
local function swat_roll(z, foe)
  local unarmed = foe:get_skill_level(skill_unarmed)
  local roll = common.dice((foe:get_skill_level(skill_melee) + unarmed * 2) // 3, 10)
  if foe:has_trait(trait_tail_cattle) then
    foe:add_msg({ player = fill(locale.gettext("You swat at the %s with your tail!"), z:name(1)) })
    roll = roll + (foe.dex_cur + unarmed) // 2
  end
  return roll
end

-- The bug lays its eggs under the skin of its target.
when.DERMATIK = { can_act = true, target_in_reach = true }
---@param params MonsterAttackParams
function attacks.DERMATIK(params)
  local z = params.monster
  local target = z:attack_target()
  if not target then return false end
  if target:uncanny_dodge() then return true end
  local foe = target:as_character()
  if not foe then return true end -- No implanting monsters for now
  local name = z:name(1)
  if z:dodge_check(foe) then
    if foe:is_avatar() then gapi.add_msg(fill(locale.gettext("The %s tries to land on you, but you dodge."), name)) end
    z:stumble()
    foe:on_dodge(z, z:get_type():obj().melee_skill * 2)
    return true
  end

  -- Can we swat the bug away?
  local dodge_roll = common.whole(z:dodge_roll())
  local swat = swat_roll(z, foe)
  if swat > dodge_roll then
    foe:add_msg({ player = fill(locale.gettext("The %s lands on you, but you swat it off."), name) })
    if z:get_hp() >= z:get_hp_max() // 2 then
      z:apply_damage(gapi.get_avatar(), BodyPartTypeId.new("torso"):int_id(), 1, false)
      z:check_dead_state()
    end
    if swat > dodge_roll * 1.5 then z:stumble() end
    return true
  end

  -- Can the bug penetrate our armor?
  local part = foe:get_random_body_part(false)
  local part_name = gapi.body_part_name_accusative(part)
  -- TODO: this looks at the armor of the avatar, even if the bug lands on someone else
  if gapi.get_avatar():get_armor_cut(part) // 3 > 4 then
    foe:add_msg({
      --~ 1$s monster name(dermatik), 2$s bodypart name in accusative.
      player = fill(locale.gettext("The %1$s lands on your %2$s, but can't penetrate your armor."), name, part_name),
    })
    z:mod_moves(-150) -- Attempted laying takes a while
    return true
  end

  z:mod_moves(-500) -- Successful laying takes a long time
  foe:add_msg({
    type = MsgType.bad,
    --~ 1$s monster name(dermatik), 2$s bodypart name in accusative.
    player = fill(locale.gettext("The %1$s sinks its ovipositor into your %2$s!"), name, part_name),
  })
  if not (foe:has_trait(trait_paraimmune) and foe:has_trait(trait_acidblood)) then
    foe:add_effect(effect_dermatik, TimeDuration.from_turns(1), part:str_id())
    gapi.send_event("dermatik_eggs_injected", { character = foe })
  end
  return true
end

---Changes the type of a blob but not its speed. A blob that regained speed this way could multiply
---without end and cover the entire map.
---@param blob Monster
---@param id MonsterTypeId
local function reshape(blob, id)
  local speed = blob:get_speed_base()
  blob:poly(id)
  blob:set_speed_base(speed)
end

---Turns a monster into a blob of its size. Returns false if the blob ate it whole.
---@param blob Monster
---@param prey Monster
---@return boolean
local function engulf(blob, prey)
  if common.avatar_sees(prey) then
    gapi.add_msg(
      MsgType.warning,
      fill(locale.gettext("%s is engulfed by %s!"), prey:disp_name(false, true), blob:disp_name(false, false))
    )
  end
  local size = prey:get_size()
  if size == MonsterSize.TINY then
    -- Just consume it
    prey:set_hp(0)
    blob:set_speed_base(blob:get_speed_base() + 5)
    return false
  elseif size == MonsterSize.SMALL then
    prey:poly(mon_blob_small)
  elseif size == MonsterSize.MEDIUM then
    prey:poly(mon_blob)
  elseif size == MonsterSize.LARGE then
    prey:poly(mon_blob_large)
  else
    -- No polymorphing huge stuff
    prey:add_effect(effect_slimed, TimeDuration.from_turns(gapi.rng(2, 10)))
  end
  prey:make_ally(blob)
  return true
end

---A blob gives some of its speed to another one, which grows with it.
---@param z Monster
---@param other Monster
local function share_speed(z, other)
  other:set_speed_base(other:get_speed_base() + 5)
  z:set_speed_base(z:get_speed_base() - 5)
  if other:get_type() == mon_blob_small and other:get_speed_base() >= 60 then
    reshape(other, mon_blob)
  elseif other:get_type() == mon_blob and other:get_speed_base() >= 80 then
    reshape(other, mon_blob_large)
  end
end

---@param mon Monster
---@return boolean
local function is_edible(mon)
  for _, id in ipairs({ "flesh", "veggy", "iflesh" }) do
    if mon:made_of(MaterialTypeId.new(id)) then return true end
  end
  return false
end

---@param z Monster
---@return boolean
local function touch_neighbors(z)
  local acted = false
  local tiles = gapi.closest_points_first(z:get_pos_ms(), 1)
  -- The first tile is its own.
  for i = 2, #tiles do
    local critter = gapi.get_creature_at(tiles[i])
    local other = critter and critter:as_monster()
    if not critter then
      -- If we're big enough, spawn a baby blob.
      local speed = z:get_speed_base()
      if speed > 85 and gapi.rng(0, 250) < speed then
        z:set_speed_base(speed - 15)
        common.grow_ally(z, { id = mon_blob_small, pos = tiles[i] })
        return true
      end
    elseif other and z:get_speed_base() > 40 and other:in_species(species_blob) then
      if other:get_type() ~= mon_blob_brain then
        acted = true
        share_speed(z, other)
      elseif other:get_hp() < other:get_hp_max() // 2 then
        -- Brain blobs don't get sped up, they heal at the cost of the other blob.
        -- But only if they are hurt badly.
        other:heal(z:get_speed_base(), true)
        z:set_hp(0)
        return false
      end
    elseif other and is_edible(other) and gapi.rng(0, z:get_hp()) > gapi.rng(other:get_hp() // 2, other:get_hp()) then
      acted = engulf(z, other)
    elseif not other then
      -- Cover people with slime
      -- TODO: Add some sort of a resistance/dodge roll
      critter:add_effect(effect_slimed, TimeDuration.from_turns(gapi.rng(0, z:get_hp())))
      return true
    end
  end
  return acted
end

when.FORMBLOB = { friendly = false }
---@param params MonsterAttackParams
function attacks.FORMBLOB(params)
  local z = params.monster
  if touch_neighbors(z) then
    -- We may have shrunk!
    if z:get_type() == mon_blob and z:get_speed_base() <= 50 then
      reshape(z, mon_blob_small)
    elseif z:get_type() == mon_blob_large and z:get_speed_base() <= 70 then
      reshape(z, mon_blob)
    end
    z:set_moves(0)
  end
  return true -- consider returning false to try again immediately if nothing happened?
end

-- Jackson draws nearby zombies into the dance. This is telepathy, doesn't take any moves.
---@param params MonsterAttackParams
function attacks.JACKSON(params)
  local z = params.monster
  local posts = gapi.closest_points_first(z:get_pos_ms(), 3)
  local allies = {}
  for _, mon in ipairs(gapi.get_monsters_if({ species_ids = { species_zombie } })) do
    if mon:get_type() ~= mon_zombie_jackson then table.insert(allies, mon) end
  end
  -- Just give the allies consistent assignments.
  -- Don't worry about trying to make the orders optimal.
  local dancers = math.min(#allies, #posts)
  local converted = false
  for i, ally in ipairs(allies) do
    local post = i <= dancers and posts[#posts * (i - 1) // dancers + 1] or z:get_pos_ms()
    if ally:get_type() ~= mon_zombie_dancer then
      ally:poly(mon_zombie_dancer)
      converted = true
    end
    ally:set_move_target(post)
    if not ally:has_effect(effect_ai_controlled) then
      ally:add_effect(effect_ai_controlled, TimeDuration.from_turns(1))
    end
  end
  if converted then common.show(z, locale.gettext("The %s lets out a high-pitched cry!")) end
  return true
end

when.FEAR_PARALYZE = { friendly = false, avatar_within = 10, sees_avatar = true }
---@param params MonsterAttackParams
function attacks.FEAR_PARALYZE(params)
  local z = params.monster
  local you = gapi.get_avatar()
  if not you:sees(z) or you:has_effect(effect_fearparalyze) then return true end
  local name = z:name(1)
  if you:has_psy_protection(4) then
    gapi.add_msg(fill(locale.gettext("The %s probes your mind, but is rebuffed!"), name))
  elseif gapi.rng(0, 20) > you:get_int() then
    gapi.add_msg(MsgType.bad, fill(locale.gettext("The terrifying visage of the %s paralyzes you."), name))
    you:add_effect(effect_fearparalyze, TimeDuration.from_turns(5))
    you:mod_moves(-4 * you:get_speed())
  else
    gapi.add_msg(fill(locale.gettext("You manage to avoid staring at the horrendous %s."), name))
  end
  return true
end

when.BRANDISH = { armed = true, friendly = false, sees_avatar = true }
function attacks.BRANDISH()
  gapi.add_msg(MsgType.warning, locale.gettext("They're brandishing a knife!"))
  gapi.add_msg(locale.gettext("Quiet, quiet"))
  return true
end

when.FLESH_GOLEM = { can_act = true, target_within = 20 }
---@param params MonsterAttackParams
function attacks.FLESH_GOLEM(params)
  local z = params.monster
  local target = z:attack_target()
  if not target then return false end
  if distance(z, target) > 1 then
    if not one_in(12) then return false end
    z:mod_moves(-200)
    -- It doesn't "nearly deafen you" when it roars from the other side of bubble
    common.sound(z, {
      volume = "120 dB",
      category = "alert",
      text = locale.gettext("a terrifying roar!"),
      id = "shout",
      variant = "roar",
    })
    return true
  end
  -- No attacking through floor, even if we can see the target somehow
  if not z:is_adjacent(target, true) then return false end
  if common.avatar_sees(z) then
    gapi.add_msg(
      fill(
        locale.gettext("%1$s swings a massive claw at %2$s!"),
        z:disp_name(false, true),
        target:disp_name(false, false)
      )
    )
  end
  z:mod_moves(-100)
  if common.dodges(z, target) then return true end

  local part = target:get_random_body_part(false)
  -- TODO: 10 bashing damage doesn't sound like a "massive claw" but a mediocre punch
  local damage = gapi.rng(5, 10)
  common.hurt(target, { source = z, part = part, type = DamageType.DT_BASH, amount = damage })
  if one_in(6) then target:add_effect(effect_downed, TimeDuration.from_minutes(3)) end
  target:add_msg({
    type = MsgType.bad,
    --~ 1$s is bodypart name, 2$d is damage value.
    player = fill(locale.gettext("Your %1$s is battered for %2$d damage!"), gapi.body_part_name(part), damage),
  })
  target:on_hit(z, part)
  return true
end

---The bird repeats what it has heard.
---@param z Monster
local function chatter(z)
  local kind = z:get_type():str()
  local speech = gapi.get_speech(kind)
  common.sound(z, { volume = speech.volume, category = "speech", text = speech.text, id = "speech", variant = kind })
end

when.PARROT = { { with_effect = "shrieking" }, { without_effect = "shrieking", one_in = 20 } }
---@param params MonsterAttackParams
function attacks.PARROT(params)
  local z = params.monster
  if not z:has_effect(effect_shrieking) then
    chatter(z)
    return true
  end
  common.sound(z, {
    volume = "120 dB",
    category = "alert",
    text = locale.gettext("a piercing wail!"),
    id = "shout",
    variant = "wail",
  })
  z:mod_moves(-40)
  return false
end

when.PARROT_AT_DANGER = { has_target = true, one_in = 20 }
---@param params MonsterAttackParams
function attacks.PARROT_AT_DANGER(params)
  chatter(params.monster)
  return true
end

-- Raises up to five skeletons, and at least one if there is room.
when.DOOT = { armed = true }
---@param params MonsterAttackParams
function attacks.DOOT(params)
  local z = params.monster
  z:mod_moves(-300)
  local seen = common.avatar_sees(z)
  if seen then gapi.add_msg(fill(locale.gettext("The %s doots its trumpet!"), z:name(1))) end
  local pos = z:get_pos_ms()
  local spooks = 0
  for _, p in ipairs(gapi.get_map():points_in_radius(pos, 2)) do
    if spooks == 5 then break end
    if gapi.is_empty(p) and (spooks == 0 or one_in(common.tile_distance(pos, p) + 3)) then
      if seen then gapi.add_msg(locale.gettext("A spooky skeleton rises from the ground!")) end
      gapi.place_critter_at(mon_skeletal_minion, p)
      spooks = spooks + 1
    end
  end
  common.sound(z, {
    volume = "140 dB",
    category = "music",
    text = locale.gettext("DOOT."),
    id = "music_instrument",
    variant = "trumpet",
  })
  return true
end

-- Egg pods hatch leeches when they see a target. The queen does it at any time, and may take root anew.
---@param params MonsterAttackParams
function attacks.LEECH_SPAWNER(params)
  local z = params.monster
  local is_queen = z:has_flag(MonsterFlag.QUEEN)
  if not is_queen and not z:attack_target() then return false end
  local roaming = 0
  for _, leech in ipairs(gapi.get_monsters_if({ species_ids = { species_leech_plant } })) do
    if not leech:has_flag(MonsterFlag.IMMOBILE) then roaming = roaming + 1 end
  end
  if roaming > 30 then return false end
  local seen = common.avatar_sees(z)
  local hatches = gapi.rng(1, 4)
  local kind = one_in(3) and mon_leech_root_runner or mon_leech_root_drone
  for _ = 1, hatches do
    local leech = gapi.place_critter_around(kind, z:get_pos_ms(), 1)
    if leech then
      if seen then
        local text = locale.gettext("An egg pod ruptures and a %s crawls out from the remains!")
        gapi.add_msg(MsgType.warning, fill(text, leech:name(1)))
      end
      if is_queen and one_in(10) then
        z:poly(mon_leech_stalk)
        if seen then
          gapi.add_msg(MsgType.warning, locale.gettext("Resplendent fronds emerge from the still intact pods!"))
        end
        return true
      end
    end
  end
  -- An egg pod does not survive this.
  if not is_queen then z:set_hp(0) end
  return true
end

-- Without a queen nearby, a leech plant becomes one.
---@param params MonsterAttackParams
function attacks.MON_LEECH_EVOLUTION(params)
  local z = params.monster
  if z:has_flag(MonsterFlag.QUEEN) then return true end
  local nearby = gapi.get_monsters_if({
    species_ids = { species_leech_plant },
    within = { pos = z:get_pos_ms(), range = 44 },
  })
  for _, leech in ipairs(nearby) do
    if leech:has_flag(MonsterFlag.QUEEN) then return true end
  end
  local seen = common.avatar_sees(z)
  z:poly(mon_leech_blossom)
  z:set_hp(z:get_hp_max())
  if seen then gapi.add_msg(MsgType.warning, fill(locale.gettext("The %s blooms into flowers!"), z:name(1))) end
  return true
end

return common.with_conditions(attacks, when)
