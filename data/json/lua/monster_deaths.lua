-- What monsters do when they die, keyed by the id that monster JSON names in `death_function`.
-- `NORMAL`, `SPLATTER` and `BROKEN`, which most monsters share, are in the engine.

---@class MonsterDeathParams
---@field monster Monster the one that died. A lookup by tile does not find it any more
---@field killer Creature? who gets the kill, if someone does

require("lua/monster_attacks/methods")
local common = require("lua/monster_attacks/common")
local fill, one_in = common.fill, common.one_in

local effect_ai_controlled = EffectTypeId.new("ai_controlled")
local effect_amigara = EffectTypeId.new("amigara")
local effect_boomered = EffectTypeId.new("boomered")
local effect_darkness = EffectTypeId.new("darkness")
local effect_glowing = EffectTypeId.new("glowing")
local effect_no_ammo = EffectTypeId.new("no_ammo")
local effect_onfire = EffectTypeId.new("onfire")
local effect_rat = EffectTypeId.new("rat")
local eyes = BodyPartTypeId.new("eyes")
local item_processor = ItypeId.new("processor")
local item_slime_scrap = ItypeId.new("slime_scrap")
local mon_blob = MonsterTypeId.new("mon_blob")
local mon_blob_brain = MonsterTypeId.new("mon_blob_brain")
local mon_blob_small = MonsterTypeId.new("mon_blob_small")
local mon_breather = MonsterTypeId.new("mon_breather")
local mon_breather_hub = MonsterTypeId.new("mon_breather_hub")
local mon_creeper_vine = MonsterTypeId.new("mon_creeper_vine")
local mon_giant_cockroach_nymph = MonsterTypeId.new("mon_giant_cockroach_nymph")
local mon_halfworm = MonsterTypeId.new("mon_halfworm")
local mon_sewer_rat = MonsterTypeId.new("mon_sewer_rat")
local mon_thing = MonsterTypeId.new("mon_thing")
local mon_zombie_dancer = MonsterTypeId.new("mon_zombie_dancer")
local mon_zombie_hulk = MonsterTypeId.new("mon_zombie_hulk")
local morale_killed_monster = MoraleTypeDataId.new("morale_killed_monster")
local species_blob = SpeciesTypeId.new("BLOB")
local species_zombie = SpeciesTypeId.new("ZOMBIE")
local technique_vorpal = MartialArtsTechniqueId.new("VORPAL")
local trait_killer = MutationBranchId.new("KILLER")
local trait_pacifist = MutationBranchId.new("PACIFIST")
local trait_psychopath = MutationBranchId.new("PSYCHOPATH")
local trait_pyromania = MutationBranchId.new("PYROMANIA")
local flag_pred1 = JsonTraitFlagId.new("PRED1")
local flag_pred2 = JsonTraitFlagId.new("PRED2")
local flag_pred3 = JsonTraitFlagId.new("PRED3")
local flag_pred4 = JsonTraitFlagId.new("PRED4")

---@type table<string, fun(params: MonsterDeathParams)>
local deaths = {}

---Whether nothing else happens when it dies, so that no corpse is left either.
---@return boolean
function Monster:has_single_death() return #self:get_type():obj():get_death_functions() == 1 end

---The noise of a body that bursts.
---@param opts { volume: string, variant: string?, text: string? } `text` has a place for the name
function Monster:make_burst_noise(opts)
  self:make_sound({
    volume = opts.volume,
    category = "combat",
    text = fill(opts.text or locale.gettext("a %s explode!"), self:name(1)),
    id = "explosion",
    variant = opts.variant or "small",
  })
end

---Explodes at once. The blast reaches farther the more damage it does.
---@param opts { damage: integer }
function Monster:blow_up(opts)
  gapi.explosion({
    pos = self:get_pos_ms(),
    damage = opts.damage,
    radius = opts.damage ^ 0.25 * math.log(0.75) / math.log(0.8),
    source = self,
    at_once = true,
  })
end

---Puts new monsters next to the dead one, until there is no room. Returns how many came.
---@param opts { type: MonsterTypeId, count: integer }
---@return integer
function Monster:release(opts)
  for placed = 0, opts.count - 1 do
    if not gapi.place_critter_around(opts.type, self:get_pos_ms(), 1) then return placed end
  end
  return opts.count
end

---Whether a sealed vehicle part keeps out what flies around, as it does with fields.
---@return boolean
function Creature:is_sealed_in()
  local who = self:as_character()
  return who ~= nil
    and who.in_vehicle
    and gapi.get_map():has_vehicle_part_with_feature_at(who:get_pos_ms(), "NOFIELDS")
end

---@param params MonsterDeathParams
function deaths.ACID(params)
  local monster = params.monster
  if monster:has_single_death() then
    monster:show({ text = locale.gettext("The %s's body dissolves into acid."), type = MsgType.mixed })
  else
    monster:show({ text = locale.gettext("The %s's body leaks acid."), type = MsgType.warning })
  end
  local acid = FieldTypeId.new("fd_acid"):int_id()
  gapi.get_map():add_field_at(monster:get_pos_ms(), acid, 3, TimeDuration.from_turns(0))
end

---Bursts over the tiles around the monster and knocks back the monsters there.
---@param visit fun(pos: TripointBubMs)? gets each tile after the blow
function Monster:burst_around(visit)
  self:make_burst_noise({ volume = "80 dB" })
  local map = gapi.get_map()
  for _, p in ipairs(map:points_in_radius(self:get_pos_ms(), 1)) do
    map:bash_tile({ pos = p, strength = 10 })
    local other = gapi.get_monster_at(p)
    if other then
      other:stumble()
      other:mod_moves(-250)
    end
    if visit then visit(p) end
  end
end

---@param opts { amount: integer, max_intensity: integer }
function Monster:spill_bile(opts)
  gapi.get_map():propagate_field({
    pos = self:get_pos_ms(),
    field = FieldTypeId.new("fd_bile"):int_id(),
    amount = opts.amount,
    max_intensity = opts.max_intensity,
  })
end

---@param params MonsterDeathParams
function deaths.BOOMER(params)
  local monster = params.monster
  monster:burst_around()
  local you = gapi.get_avatar()
  if monster:tiles_to(you) == 1 and not you:is_sealed_in() then
    you:add_env_effect({ effect = effect_boomered, part = eyes, strength = 2, duration = TimeDuration.from_turns(24) })
  end
  monster:spill_bile({ amount = 15, max_intensity = 1 })
end

---Covers a creature with bile that glows.
function Creature:splash_with_glow()
  self:add_env_effect({ effect = effect_boomered, part = eyes, strength = 5, duration = TimeDuration.from_turns(25) })
  local tries = 0
  while tries < gapi.rng(2, 4) and not (tries > 0 and self:has_effect(effect_glowing)) do
    self:add_env_effect({
      effect = effect_glowing,
      part = self:get_random_body_part(false):str_id(),
      strength = 4,
      duration = TimeDuration.from_minutes(4),
    })
    tries = tries + 1
  end
end

---@param params MonsterDeathParams
function deaths.BOOMER_GLOW(params)
  local monster = params.monster
  monster:burst_around(function(pos)
    local creature = gapi.get_creature_at(pos)
    if creature and not creature:is_sealed_in() then creature:splash_with_glow() end
  end)
  monster:spill_bile({ amount = 30, max_intensity = 2 })
end

-- Without this hub every creeper vine withers, those of other hubs too.
---@param params MonsterDeathParams
function deaths.KILL_VINES(params)
  for _, vine in ipairs(gapi.get_monsters_if({ type_ids = { mon_creeper_vine } })) do
    vine:die(params.monster)
  end
end

-- A cut vine takes no other vine with it: each one next to it still holds on to itself.
function deaths.VINE_CUT() end

---@param params MonsterDeathParams
function deaths.TRIFFID_HEART(params)
  params.monster:show({
    text = locale.gettext("The surrounding roots begin to crack and crumble."),
    type = MsgType.warning,
  })
  gapi.add_timed_event({ type = "roots_die", delay = TimeDuration.from_minutes(10) })
end

---@param params MonsterDeathParams
function deaths.FUNGUS(params)
  local monster = params.monster
  --~ the sound of a fungus dying
  monster:make_sound({ volume = "60 dB", category = "combat", text = locale.gettext("Pouf!"), id = "misc", variant = "puff" })
  local map = gapi.get_map()
  local center = monster:get_pos_ms()
  local spore_chance = gapi.get_option_float("FUNGUS_SPORE_CHANCE")
  for _, p in ipairs(map:points_in_radius(center, 1)) do
    -- Nobody gets the kills of the spores, because the monster is dead.
    if map:is_passable(p) or map:is_obstructed_by_vehicle(center, p) then
      map:fungalize({ pos = p, radius = 0, spore_chance = spore_chance })
    end
  end
end

---@param params MonsterDeathParams
function deaths.DISINTEGRATE(params)
  params.monster:show({ text = locale.gettext("The %s disintegrates!"), type = MsgType.good })
end

-- Hallucinations and summoned monsters end like this too.
---@param params MonsterDeathParams
function deaths.DISAPPEAR(params)
  params.monster:show({ text = locale.gettext("The %s disappears."), type = MsgType.good })
end

---@param params MonsterDeathParams
function deaths.MELT(params)
  params.monster:show({ text = locale.gettext("The %s melts away."), type = MsgType.good })
end

---@param params MonsterDeathParams
function deaths.WORM(params)
  local monster = params.monster
  if monster:has_single_death() then
    monster:show({ text = locale.gettext("The %s splits in two!"), type = MsgType.good })
  else
    monster:show({ text = locale.gettext("Two worms crawl out of the %s's corpse."), type = MsgType.warning })
  end
  monster:release({ type = mon_halfworm, count = 2 })
end

---@param params MonsterDeathParams
function deaths.PREG_ROACH(params)
  local monster = params.monster
  for _ = 1, monster:release({ type = mon_giant_cockroach_nymph, count = gapi.rng(1, 3) }) do
    monster:show({
      text = locale.gettext("A cockroach nymph crawls out of the pregnant giant cockroach corpse."),
      type = MsgType.warning,
    })
  end
end

---@param params MonsterDeathParams
function deaths.BLOBSPLIT(params)
  local monster = params.monster
  local pos = monster:get_pos_ms()
  local speed = monster:get_speed() - gapi.rng(30, 50)
  gapi.get_map():spawn_items({ pos = pos, item = item_slime_scrap, count = 1 })
  if monster:get_speed() <= 0 then
    monster:show({ text = locale.gettext("The %s splatters apart."), type = MsgType.good })
    return
  end
  if monster:has_single_death() then
    monster:show({ text = locale.gettext("The %s splits in two!"), type = MsgType.good })
  else
    monster:show({ text = locale.gettext("Two small blobs slither out of the corpse."), type = MsgType.bad })
  end
  for _ = 1, 2 do
    local blob = gapi.place_critter_around(speed < 50 and mon_blob_small or mon_blob, pos, 1)
    if blob then
      blob:make_ally(monster)
      blob:set_speed_base(speed)
      blob:set_hp(speed)
    end
  end
end

---@param params MonsterDeathParams
function deaths.BRAINBLOB(params)
  for _, blob in ipairs(gapi.get_monsters_if({ species_ids = { species_blob } })) do
    if blob:get_type() ~= mon_blob_brain then blob:remove_effect(effect_ai_controlled) end
  end
  deaths.BLOBSPLIT(params)
end

---@param params MonsterDeathParams
function deaths.JACKSON(params)
  for _, critter in ipairs(gapi.get_monsters_if({})) do
    if critter:get_type() == mon_zombie_dancer then
      critter:poly(mon_zombie_hulk)
      critter:remove_effect(effect_ai_controlled)
    end
    -- Once for each monster that lives, dancer or not.
    params.monster:show({ text = locale.gettext("The music stops!"), type = MsgType.warning })
  end
end

-- Only the last one of its kind frees the avatar and leaves an artifact.
---@param params MonsterDeathParams
function deaths.AMIGARA(params)
  local monster = params.monster
  if #gapi.get_monsters_if({ type_ids = { monster:get_type() }, limit = 1 }) > 0 then return end
  local you = gapi.get_avatar()
  if you:has_effect(effect_amigara) then
    you:remove_effect(effect_amigara)
    gapi.add_msg(locale.gettext("Your obsession with the fault fades away…"))
  end
  gapi.get_map():spawn_artifact_at(monster:get_pos_ms())
end

---@param params MonsterDeathParams
function deaths.THING(params) gapi.place_critter_at(mon_thing, params.monster:get_pos_ms()) end

local blast_damage = {
  [MonsterSize.TINY] = 10,
  [MonsterSize.SMALL] = 20,
  [MonsterSize.MEDIUM] = 30,
  [MonsterSize.LARGE] = 40,
  [MonsterSize.HUGE] = 50,
}

---@param params MonsterDeathParams
function deaths.EXPLODE(params)
  local monster = params.monster
  monster:blow_up({ damage = blast_damage[monster:get_type():obj().size] or 20 })
end

-- The computer of a searchlight does not survive the blast.
---@param params MonsterDeathParams
function deaths.FOCUSEDBEAM(params)
  local monster = params.monster
  local map = gapi.get_map()
  local pos = monster:get_pos_ms()
  for _, item in ipairs(map:get_items_at(pos):items()) do
    if item:get_type() == item_processor then map:remove_item_at(pos, item) end
  end
  monster:blow_up({ damage = 20 })
end

---@param params MonsterDeathParams
function deaths.RATKING(params)
  local monster = params.monster
  gapi.get_avatar():remove_effect(effect_rat)
  monster:show({ text = locale.gettext("Rats suddenly swarm into view."), type = MsgType.warning })
  monster:release({ type = mon_sewer_rat, count = 7 })
end

---@param params MonsterDeathParams
function deaths.DARKMAN(params)
  gapi.get_avatar():remove_effect(effect_darkness)
  deaths.MELT(params)
end

---@param params MonsterDeathParams
function deaths.GAS(params)
  local monster = params.monster
  monster:make_burst_noise({ volume = "80 dB" })
  gapi.get_map():emit_field({ pos = monster:get_pos_ms(), source = FieldEmitId.new("emit_toxic_blast") })
end

---@param params MonsterDeathParams
function deaths.SMOKEBURST(params)
  local monster = params.monster
  monster:make_burst_noise({ volume = "80 dB" })
  gapi.get_map():emit_field({ pos = monster:get_pos_ms(), source = FieldEmitId.new("emit_smoke_blast") })
end

---@param params MonsterDeathParams
function deaths.FUNGALBURST(params)
  local monster = params.monster
  local map = gapi.get_map()
  local pos = monster:get_pos_ms()
  -- Poison against fungus leaves nothing that could burst.
  if map:get_field_int_at(pos, FieldTypeId.new("fd_fungicidal_gas"):int_id()) ~= 0 then
    monster:show({ text = locale.gettext("The %s inflates and melts away."), type = MsgType.good })
    return
  end
  monster:make_burst_noise({ volume = "90 dB", text = locale.gettext("a %s explodes!") })
  map:emit_field({ pos = pos, source = FieldEmitId.new("emit_fungal_blast") })
end

---Whether the weapon cuts well enough and is large enough to become vorpal.
---@return boolean
function Item:can_become_vorpal()
  return self:get_melee_damage(DamageType.DT_CUT) >= self:get_melee_damage(DamageType.DT_BASH) * 1.5
    and self:volume():to_milliliter() > 500
    and not self:has_technique(technique_vorpal)
end

-- Snicker-snack!
---@param params MonsterDeathParams
function deaths.JABBERWOCKY(params)
  local monster = params.monster
  local killer = params.killer and params.killer:as_character()
  local weapon = killer and killer:is_avatar() and killer:get_weapon()
  if killer and weapon and weapon:can_become_vorpal() then
    if killer:sees(monster) then
      --~ %s is the possessive form of the monster's name
      local text = locale.gettext("As the flames in %s eyes die out, your weapon seems to shine slightly brighter.")
      killer:tell({ text = fill(text, monster:disp_name(true, false)), kind = MsgType.info })
    end
    weapon:add_technique(technique_vorpal)
  end
  monster:leave_corpse()
end

---@param params MonsterDeathParams
function deaths.GAMEOVER(params)
  gapi.add_msg(MsgType.bad, fill(locale.gettext("The %s was destroyed!  GAME OVER!"), params.monster:name(1)))
  gapi.get_avatar():set_part_hp_cur(BodyPartTypeId.new("torso"):int_id(), 0)
end

function deaths.KILL_BREATHERS()
  for _, breather in ipairs(gapi.get_monsters_if({ type_ids = { mon_breather_hub, mon_breather } })) do
    breather:die(nil)
  end
end

---@class LitBomb
---@field type ItypeId
---@field charges integer

-- What the bombs of these drones are when they are lit.
local drone_bombs = {
  bot_grenade_hack = { type = "grenade_act", charges = 5 },
  bot_flashbang_hack = { type = "flashbang_act", charges = 5 },
  bot_gasbomb_hack = { type = "gasbomb_act", charges = 20 },
  bot_c4_hack = { type = "c4armed", charges = 10 },
  bot_mininuke_hack = { type = "mininuke_act", charges = 20 },
}

---@param id ItypeId
---@return LitBomb?
local function light_bomb(id)
  local bomb = drone_bombs[id:str()]
  if bomb then return { type = ItypeId.new(bomb.type), charges = bomb.charges } end
  local lit = id:obj():get_transform()
  return lit and { type = lit.target, charges = lit.target_charges }
end

---Picks up to this many of the bombs that the monster still carries, each with the same chance.
---@param opts { count: integer }
---@return ItypeId[]
function Monster:pick_bombs(opts)
  ---@type { id: ItypeId, count: integer }[]
  local stock = {}
  local total = 0
  for _, id in ipairs(self:get_ammo_types()) do
    local count = math.max(self:get_ammo(id) or 0, 0)
    table.insert(stock, { id = id, count = count })
    total = total + count
  end
  local picked = {}
  for _ = 1, math.min(opts.count, total) do
    local roll = gapi.rng(1, total)
    for _, bombs in ipairs(stock) do
      roll = roll - bombs.count
      if roll <= 0 then
        bombs.count = bombs.count - 1
        table.insert(picked, bombs.id)
        break
      end
    end
    total = total - 1
  end
  return picked
end

---@param params MonsterDeathParams
function deaths.DETONATE(params)
  local monster = params.monster
  ---@type LitBomb[]
  local bombs = {}
  for _, id in ipairs(monster:pick_bombs({ count = 3 })) do
    local bomb = light_bomb(id)
    if bomb then
      table.insert(bombs, bomb)
    else
      gdebug.log_warn(string.format("%s cannot detonate %s", monster:get_type():str(), id:str()))
    end
  end
  if #bombs == 0 then
    monster:show({
      text = locale.gettext("The %s's hands fly to its pockets, but there's nothing left in them."),
      type = MsgType.info,
    })
  else
    monster:show({
      text = locale.gettext("The %s's hands fly to its remaining pockets, opening them!"),
      type = MsgType.bad,
    })
  end
  -- The corpse remembers this, so that it has no bombs if it rises again.
  monster:add_effect(effect_no_ammo, TimeDuration.from_turns(1))
  monster:leave_corpse()
  local map = gapi.get_map()
  for _, bomb in ipairs(bombs) do
    local age = gapi.current_turn() - gapi.start_of_cataclysm()
    local lit = gapi.create_old_item({ type = bomb.type, age = age })
    lit.charges = bomb.charges
    lit:activate()
    map:add_item(monster:get_pos_ms(), lit)
  end
end

---@param params MonsterDeathParams
function deaths.BROKEN_AMMO(params)
  local monster = params.monster
  if gapi.get_avatar():sees(monster:get_pos_ms()) then
    local text = locale.gettext("The %s's interior compartment sizzles with destructive energy.")
    gapi.add_msg(MsgType.info, fill(text, monster:name(1)))
  end
  monster:leave_wreck()
end

---Pours fire over a tile.
---@param opts { pos: TripointBubMs, amount: integer }
function Map:pour_fire(opts)
  local fire = FieldTypeId.new("fd_fire"):int_id()
  self:propagate_field({ pos = opts.pos, field = fire, amount = opts.amount, max_intensity = 3 })
end

---Tells an avatar who loves fire how good it is, if they see it.
---@param text string
function Monster:please_pyromaniac(text)
  if gapi.get_avatar():has_trait(trait_pyromania) then self:show({ text = text, type = MsgType.good }) end
end

---@param params MonsterDeathParams
function deaths.FIREBALL(params)
  local monster = params.monster
  if not monster:has_effect(effect_onfire) or not one_in(2) then
    monster:leave_corpse()
    return
  end
  gapi.get_map():pour_fire({ pos = monster:get_pos_ms(), amount = 15 })
  monster:make_burst_noise({ volume = "140 dB", variant = "default" })
  monster:please_pyromaniac(locale.gettext("I love the smell of burning zed in the morning."))
end

-- Like a fireball, but bigger and certain.
---@param params MonsterDeathParams
function deaths.CONFLAGRATION(params)
  local monster = params.monster
  local map = gapi.get_map()
  local pos = monster:get_pos_ms()
  if monster:has_effect(effect_onfire) then
    for _, p in ipairs(map:points_in_radius(pos, 1)) do
      map:pour_fire({ pos = p, amount = 18 })
    end
    monster:make_burst_noise({ volume = "110 dB" })
    monster:please_pyromaniac(locale.gettext("Toasty!"))
  elseif one_in(2) then
    map:pour_fire({ pos = pos, amount = 1 })
    gapi.add_msg(MsgType.bad, fill(locale.gettext("The %s bursts into flames as it dies!"), monster:name(1)))
  else
    gapi.add_msg(MsgType.good, locale.gettext("The flames sputter and die out."))
  end
end

local guilt_range = 5
-- After this many kills of one kind, the player does not care any more.
local most_guilty_kills = 100

---Whether the character kills without remorse.
---@return boolean
function Character:is_remorseless()
  return self:has_trait(trait_psychopath)
    or self:has_trait(trait_killer)
    or self:has_trait_flag(flag_pred3)
    or self:has_trait_flag(flag_pred4)
end

---How much less a kill weighs on the character if the victim was a zombie.
---@param penalty integer
---@return integer
function Character:ease_zombie_guilt(penalty)
  penalty = penalty // 10
  if self:has_trait(trait_pacifist) then return penalty * 5 end
  if self:has_trait_flag(flag_pred1) then return penalty // 4 end
  if self:has_trait_flag(flag_pred2) then return penalty // 5 end
  return penalty
end

-- The engine calls this for each kill of a monster with the flag GUILT, and for the humans that a pacifist kills.
---@param params MonsterDeathParams
function deaths.GUILT(params)
  local monster = params.monster
  local you = gapi.get_avatar()
  if you:is_remorseless() or monster:tiles_to(you) > guilt_range then return end
  -- With hit points left, it did not die of a blow.
  if monster:get_hp() >= 0 then return end
  local kills = gapi.get_kill_count({ who = you, mon_ids = { monster:get_type() } })
  if kills == most_guilty_kills then
    --~ Message after killing a lot of monsters which would normally affect the morale negatively. %s is the monster name, it will be pluralized with a number of 100.
    local text = locale.gettext("After killing so many bloody %s you no longer care about their deaths anymore.")
    gapi.add_msg(MsgType.good, fill(text, monster:name(most_guilty_kills)))
  end
  if kills >= most_guilty_kills then return end

  if you:has_trait_flag(flag_pred1) then
    gapi.add_msg(MsgType.neutral, locale.gettext("Culling the weak is distasteful, but necessary."))
  elseif kills >= 25 then
    gapi.add_msg(MsgType.bad, fill(locale.gettext("You feel remorse for killing %s."), monster:name(1)))
  else
    gapi.add_msg(MsgType.bad, fill(locale.gettext("You feel guilty for killing %s."), monster:name(1)))
  end

  -- Each kill makes the next one easier. The share is rounded to single precision, which decides
  -- whether a product such as 50 * 0.9 ends just below a whole number: 10 kills leave 44, not 45.
  local share = 1.0 - string.unpack("f", string.pack("f", kills / most_guilty_kills))
  local penalty = math.floor(50 * share)
  if monster:in_species(species_zombie) then penalty = you:ease_zombie_guilt(penalty) end
  local duration = TimeDuration.from_turns(math.floor(TimeDuration.from_minutes(30):to_turns() * share))
  local decay_start = TimeDuration.from_turns(math.floor(TimeDuration.from_minutes(3):to_turns() * share))
  you:add_morale(morale_killed_monster, -penalty, -math.floor(250 * share), duration, decay_start, false)
end

return deaths
