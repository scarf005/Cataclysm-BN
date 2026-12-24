-- Special attacks that hurt nobody directly: monsters that eat, breed, merge, raise the dead or leave.

require("lua/monster_attacks/methods")
local common = require("lua/monster_attacks/common")
local one_in, distance, fill, whole = common.one_in, common.distance, common.fill, common.whole

local effect_dazed = EffectTypeId.new("dazed")
local effect_deaf = EffectTypeId.new("deaf")
local effect_grown_of_fuse = EffectTypeId.new("grown_of_fuse")
local effect_has_bag = EffectTypeId.new("has_bag")
local effect_paid = EffectTypeId.new("paid")
local effect_pet = EffectTypeId.new("pet")
local effect_raising = EffectTypeId.new("raising")
local faction_ant = MonsterFactionId.new("ant")
local item_ant_egg = ItypeId.new("ant_egg")
local mat_flesh = MaterialTypeId.new("flesh")
local mat_human_flesh = MaterialTypeId.new("hflesh")
local mon_acid_ant_larva = MonsterTypeId.new("mon_ant_acid_larva")
local mon_acid_ant_queen = MonsterTypeId.new("mon_ant_acid_queen")
local mon_ant_larva = MonsterTypeId.new("mon_ant_larva")
local mon_headless_dog_thing = MonsterTypeId.new("mon_headless_dog_thing")
local mon_tindalos_afterimage = MonsterTypeId.new("mon_hound_tindalos_afterimage")
local species_zombie = SpeciesTypeId.new("ZOMBIE")
-- From this much on, a shriek does not daze.
local safe_hearing_protection = 40

local attacks = {}
---@type table<string, MonsterAttackWhen>
local when = {}

---@return TimeDuration
local function no_time() return TimeDuration.from_turns(0) end

---Removes this many charges of an item, or the item if it has none.
---@param item Item
---@param opts { charges: integer }
local function eat(item, opts)
  if item:is_stackable() and item.charges > opts.charges then
    item:mod_charges(-opts.charges)
  else
    item:detach()
  end
end

---@param params MonsterAttackParams
function attacks.EAT_CROP(params)
  local map = gapi.get_map()
  for _, tile in ipairs(map:find_tiles({ pos = params.monster:get_pos_ms(), radius = 1, flag = "PLANT" })) do
    local base = map:get_furn_at(tile):obj():get_plant_base()
    if base and one_in(4) then
      map:set_furn_at(tile, base:int_id())
      map:clear_items_at(tile)
      return true
    end
  end
  return true
end

---@param params MonsterAttackParams
function attacks.EAT_FOOD(params)
  local monster = params.monster
  local map = gapi.get_map()
  local avatar_pos = gapi.get_avatar():get_pos_ms()
  local egg = monster:get_type():obj():get_egg()
  local nearby = gapi.get_items_if({ pos = monster:get_pos_ms(), radius = 1, is_food = true, nested = false })
  for _, food in ipairs(nearby) do
    local pos = food:bub_pos()
    -- Protect crop seeds from carnivores, give omnivores EAT_CROP special also
    local is_crop = map:has_flag_at("PLANT", pos)
    -- Don't snap up food RIGHT under the player's nose.
    local is_yours = monster.friendly ~= 0 and common.tile_distance(avatar_pos, pos) <= 2
    -- Fun limit prevents scavengers from eating feces
    local is_edible = food:get_comestible_fun() >= -20 and food:get_type() ~= egg
    if is_edible and not is_crop and not is_yours then
      eat(food, { charges = 1 })
      return true
    end
  end
  return true
end

---Ants next to the queen that can still grow up.
---@return Monster[]
function Monster:find_young_ants()
  local ants = {}
  for _, creature in ipairs(gapi.get_map():get_creatures_in_radius(self:get_pos_ms(), 2)) do
    local ant = creature:as_monster()
    local mtype = ant and ant:get_type():obj()
    if ant and mtype and mtype.upgrades and mtype:get_default_faction() == faction_ant then table.insert(ants, ant) end
  end
  return ants
end

---One egg from each free tile around the queen.
---@return Item[]
function Monster:find_eggs()
  local map = gapi.get_map()
  local eggs = {}
  local last ---@type TripointBubMs?
  local nearby = gapi.get_items_if({ pos = self:get_pos_ms(), radius = 2, type = item_ant_egg, nested = false })
  -- The items of one tile follow each other.
  for _, egg in ipairs(nearby) do
    local pos = egg:bub_pos()
    if pos ~= last and map:is_passable(pos) and gapi.is_empty(pos) then table.insert(eggs, egg) end
    last = pos
  end
  return eggs
end

---@param params MonsterAttackParams
function attacks.ANTQUEEN(params)
  local queen = params.monster
  local ants = queen:find_young_ants()
  if #ants > 0 then
    -- It takes a while
    queen:mod_moves(-100)
    local ant = assert(ants[gapi.rng(1, #ants)])
    if queen:is_seen() and ant:is_seen() then
      local text = locale.gettext("The %1$s feeds an %2$s and it grows!")
      gapi.add_msg(MsgType.warning, fill(text, queen:name(1), ant:name(1)))
    end
    ant:poly(ant:get_type():obj().upgrade_into)
    return true
  end

  local eggs = queen:find_eggs()
  if #eggs == 0 then
    queen:show({ text = locale.gettext("The %s lays an egg!") })
    gapi.get_map():create_item_at(queen:get_pos_ms(), item_ant_egg, 1)
    return true
  end
  queen:mod_moves(-20 * #eggs)
  queen:show({ text = locale.gettext("The %s tends nearby eggs, and they hatch!"), type = MsgType.warning })
  local larva = queen:get_type() == mon_acid_ant_queen and mon_acid_ant_larva or mon_ant_larva
  for _, egg in ipairs(eggs) do
    if queen:raise_ally({ id = larva, pos = egg:bub_pos() }) then egg:detach() end
  end
  return true
end

---@param creature Creature
---@return boolean
local function is_safe_from_shrieks(creature)
  if creature:is_immune_effect(effect_deaf) then return true end
  local who = creature:as_character()
  return who ~= nil and who:get_hearing_protection() >= safe_hearing_protection
end

when.SHRIEK_STUN = { can_act = true, with_effect = "shrieking", target_within = 7 }
-- A cone of sound. It shakes the tiles and dazes who stands there.
---@param params MonsterAttackParams
function attacks.SHRIEK_STUN(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  local from, to = monster:get_pos_ms(), target:get_pos_ms()
  -- Currently the cone is 2D, so don't use it for 3D attacks
  if from.z ~= to.z then return false end
  local map = gapi.get_map()
  local cone = map:get_cone({ from = from, to = to, range = 4, half_angle = Angle.from_degrees(20) })
  map:bash_tiles({ tiles = cone, strength = 4 })
  local dist = distance(monster, target)
  for _, tile in ipairs(cone) do
    local creature = gapi.get_creature_at(tile)
    if creature and one_in(dist // 2) and not is_safe_from_shrieks(creature) then
      local duration = TimeDuration.from_turns(gapi.rng(60, 120))
      creature:add_effect(effect_dazed, duration, nil, gapi.rng(1, (15 - dist) // 3))
    end
  end
  return true
end

---@param params MonsterAttackParams
function attacks.ABSORB_MEAT(params)
  local monster = params.monster
  -- No more than a tenth of its own volume, times the volume of a meat chunk in liters
  -- TODO: dynamically get volume of meat
  local most_liters = whole(whole(monster:get_volume():to_liter()) / 10 * 0.5)
  local nearby = gapi.get_items_if({
    pos = monster:get_pos_ms(),
    radius = 1,
    material = { mat_flesh, mat_human_flesh },
    nested = false,
  })
  for _, meat in ipairs(nearby) do
    -- What it mainly is, not what it also has in it
    local base = meat:made_of()[1]
    if base == mat_flesh or base == mat_human_flesh then
      local name = meat:tname(1, true, 0)
      local count = meat:is_stackable() and meat.charges or 1
      local milliliters = meat:volume(false):to_milliliter() // count
      -- We have a max size of meat here to avoid absorbing whole corpses.
      if milliliters > most_liters * 1000 then
        local text = locale.gettext("The %1$s quivers hungrily in the direction of the %2$s.")
        gapi.add_msg(MsgType.info, fill(text, monster:name(1), name))
        return false
      end
      local eaten = meat:is_stackable() and math.min(most_liters, gapi.rng(1, count)) or 1
      -- One hit point for each 100 milliliters
      monster:heal(eaten * milliliters // 100, true)
      if eaten > 0 then eat(meat, { charges = eaten }) end
      if monster:is_seen() then
        local text = locale.gettext("The %1$s absorbs the %2$s, growing larger.")
        gapi.add_msg(MsgType.warning, fill(text, monster:name(1), name))
      end
      return true
    end
  end
  return false
end

---@param opts { speaker: string } the id of its lines
function Monster:say_line(opts)
  local speech = gapi.get_speech(opts.speaker)
  self:make_sound({ volume = speech.volume, category = "electronic_speech", text = speech.text })
end

-- A robot that is neither paid nor friendly has nothing to do here.
when.PAID_BOT = { { with_effect = "paid" }, { friendly = true } }
---@param params MonsterAttackParams
function attacks.PAID_BOT(params)
  local monster = params.monster
  local is_pet = monster.friendly == -1
  if monster:has_effect(effect_paid) then
    local is_ending = monster:get_effect_dur(effect_paid) < TimeDuration.from_minutes(1)
    if is_ending and gapi.once_every(TimeDuration.from_seconds(20)) then
      monster:say_line({ speaker = "mon_grocerybot_running_out_of_friendship" })
    end
    return false
  end
  -- If the pet effect runs out we're no longer friends
  if is_pet and monster:has_effect(effect_pet) then
    monster.friendly = 0
    if #monster:get_items() > 0 then
      monster:drop_items_here()
      monster:remove_effect(effect_has_bag)
      local text = locale.gettext("The %s dumps the contents of its bag on the ground and drops the bag on top of it.")
      gapi.add_msg(MsgType.info, fill(text, monster:get_name()))
    end
    monster:say_line({ speaker = "mon_grocerybot_friendship_done" })
    monster:remove_effect(effect_pet)
    return true
  end
  if is_pet and gapi.once_every(TimeDuration.from_hours(3)) then
    monster:say_line({ speaker = "mon_grocerybot_hacked" })
  end
  return false
end

---An ally next to the monster that is no larger than it.
---@return Monster?
function Monster:find_smaller_ally()
  for _, creature in ipairs(gapi.get_map():get_creatures_in_radius(self:get_pos_ms(), 1)) do
    local ally = creature:as_monster()
    if
      ally
      and ally:get_pos_ms() ~= self:get_pos_ms()
      and ally.faction == self.faction
      and ally:get_size() <= self:get_size()
    then
      return ally
    end
  end
  return nil
end

-- Don't max out fusion while just vibing away from targets.
when.ZOMBIE_FUSE = { has_target = true }
---@param params MonsterAttackParams
function attacks.ZOMBIE_FUSE(params)
  local monster = params.monster
  local ally = monster:find_smaller_ally()
  if not ally then return false end
  local growth = monster:get_effect(effect_grown_of_fuse)
  if
    monster:has_effect(effect_grown_of_fuse)
    and monster:get_hp() + ally:get_hp() > monster:get_hp_max() + growth:get_max_intensity()
  then
    return false
  end
  if monster:is_seen() then
    gapi.add_msg(fill(locale.gettext("The %1$s fuses with the %2$s."), ally:name(1), monster:name(1)))
  end
  monster:mod_moves(-200)
  local bonus = ally:get_hp_max() + growth:get_intensity()
  monster:add_effect(effect_grown_of_fuse, TimeDuration.from_days(10), nil, bonus)
  monster:heal(ally:get_hp(), true)
  ally.death_drops = false
  ally:die(monster)
  return true
end

when.DOGTHING = { avatar_sees = true, one_in = 3 }
---@param params MonsterAttackParams
function attacks.DOGTHING(params)
  local monster = params.monster
  gapi.add_msg(fill(locale.gettext("The %s's head explodes in a mass of roiling tentacles!"), monster:name(1)))
  local blood = monster:get_type():obj():get_blood_type()
  if blood and not monster:is_hallucination() then
    gapi.get_map():add_splash({ pos = monster:get_pos_ms(), field = blood:int_id(), radius = 2, intensity = 3 })
  end
  monster.friendly = 0
  monster:poly(mon_headless_dog_thing)
  return false
end

when.SUICIDE = { target_within = 2 }
---@param params MonsterAttackParams
function attacks.SUICIDE(params)
  params.monster:die(params.monster)
  return false
end

---@param params MonsterAttackParams
function attacks.DISAPPEAR(params)
  params.monster:vanish()
  return true
end

when.TINDALOS_TELEPORT = { has_target = true }
---@param params MonsterAttackParams
function attacks.TINDALOS_TELEPORT(params)
  local monster = params.monster
  local target = monster:attack_target()
  if not target then return false end
  local old_pos = monster:get_pos_ms()
  if one_in(7) then
    local afterimage = gapi.place_critter_around(mon_tindalos_afterimage, old_pos, 1)
    if afterimage then
      monster:mod_moves(-140)
      afterimage:make_ally(monster)
      if monster:is_seen() then
        gapi.add_msg(
          MsgType.warning,
          locale.gettext("The hound's movements chaotically rewind as a living afterimage splits from it!")
        )
      end
    end
  end
  if distance(monster, target) <= 5 then return true end

  local map = gapi.get_map()
  local corners = map:find_tiles({ pos = target:get_pos_ms(), radius = 4, corner = true, empty = true })
  for _, corner in ipairs(corners) do
    monster:set_pos_ms(corner)
    -- Not teleporting if it means losing sight of our current target
    if monster:sees(target) then
      local rift = FieldTypeId.new("fd_tindalos_rift"):int_id()
      map:add_field_at(old_pos, rift, 2, no_time())
      map:add_field_at(corner, rift, 2, no_time())
      monster:show({ text = locale.gettext("The %s dissipates and reforms close by."), type = MsgType.bad })
      return true
    end
  end
  -- couldn't teleport without losing sight of target
  monster:set_pos_ms(old_pos)
  return true
end

---Wins back some of the speed that raising the dead cost, and what being raised itself did.
---The chance grows as the speed falls, so that it takes the same time at every speed.
function Monster:regain_speed()
  local full, base = self:get_type():obj().speed, self:get_speed_base()
  if one_in(whole(15 * base / full)) then self:set_speed_base(math.min(full, whole(base + 0.1 * full))) end
end

---The zombie corpses that the monster could raise within 10 tiles.
---@return Item[]
function Monster:find_corpses()
  local map, from = gapi.get_map(), self:get_pos_ms()
  local fire = FieldTypeId.new("fd_fire"):int_id()
  local corpses = {}
  for _, corpse in ipairs(gapi.get_items_if({ pos = from, radius = 10, can_revive = true, nested = false })) do
    local mtype, pos = corpse:get_mtype():obj(), corpse:bub_pos()
    if
      mtype:in_species(species_zombie)
      and not mtype:has_flag(MonsterFlag.NO_NECRO)
      and gapi.is_empty(pos)
      and map:get_field_int_at(pos, fire) <= 1
      and map:sees(from, pos)
    then
      table.insert(corpses, corpse)
    end
  end
  return corpses
end

---How long the monster must charge to raise a corpse. More if it is damaged or burnt.
---@param corpse Item
---@return integer
local function raise_score(corpse)
  return (corpse:get_damage_level(4) + 1) * corpse:get_mtype():obj().hp + corpse:get_burnt()
end

---Whether a zombie is near that the monster could raise if it died.
---@return boolean
function Monster:has_zombie_ally()
  local zombies = gapi.get_monsters_if({
    flags = { MonsterFlag.REVIVES },
    species_ids = { species_zombie },
    within = { pos = self:get_pos_ms(), range = 10.9 },
  })
  for _, zombie in ipairs(zombies) do
    if
      zombie:get_pos_ms() ~= self:get_pos_ms()
      and self:attitude_to(zombie) == Attitude.Friendly
      and self:has_in_reach({ target = zombie, range = 10 })
    then
      return true
    end
  end
  return false
end

---Raises one of these corpses, which costs speed.
---@param corpses Item[]
function Monster:raise_one_of(corpses)
  local corpse = assert(corpses[gapi.rng(1, #corpses)])
  local full = self:get_type():obj().speed
  local penalty = 0.1 + corpse:get_damage_level(4) * 0.1
  local zombie = gapi.get_map():revive_corpse(corpse)
  if not zombie then return end
  self:show({ text = locale.gettext("The %s gestures at a nearby corpse."), type = MsgType.info })
  self:remove_effect(effect_raising)
  -- Takes one turn
  self:mod_moves(-full)
  -- Between 10% and 50% slower, by how damaged the corpse is
  self:set_speed_base(whole(self:get_speed_base() - penalty * full))
  zombie:make_ally(self)
  if zombie:is_seen() then
    zombie:show({ text = locale.gettext("A nearby %s rises from the dead!"), type = MsgType.warning })
  elseif self:is_seen() then
    -- We saw the necromancer but not the revival
    gapi.add_msg(MsgType.info, locale.gettext("But nothing seems to happen."))
  end
end

---@param params MonsterAttackParams
function attacks.RESURRECT(params)
  local monster = params.monster
  monster:regain_speed()
  local charge = monster:get_effect_int(effect_raising) * 40
  local corpses = monster:find_corpses()
  local minute = TimeDuration.from_minutes(1)

  if #corpses > 0 and charge == 0 then
    -- Since we have a target, start charging to raise it.
    monster:show({ text = locale.gettext("The %s throws its arms wide."), type = MsgType.info })
    while monster:get_moves() >= 0 do
      monster:add_effect(effect_raising, minute)
      monster:mod_moves(-100)
    end
    return false
  end

  local ready = {}
  local lowest_score = math.huge
  for _, corpse in ipairs(corpses) do
    local score = raise_score(corpse)
    lowest_score = math.min(lowest_score, score)
    if score <= charge then table.insert(ready, corpse) end
  end
  if #ready > 0 then
    -- We're reviving someone/could revive someone, calm down.
    monster.anger = 5
    -- We can only resurrect so many times in a time period
    if monster:get_speed_base() <= monster:get_type():obj().speed // 2 then return false end
    monster:raise_one_of(ready)
    return true
  end

  if #corpses > 0 then
    -- There was a corpse, but we haven't charged enough.
    if monster:is_seen() and gapi.x_in_y(1, math.sqrt(lowest_score / 30)) then
      monster:show({ text = locale.gettext("The %s gesticulates wildly."), type = MsgType.info })
    end
    if monster:get_moves() >= 0 then
      monster:add_effect(effect_raising, minute)
      monster:mod_moves(-100)
      return false
    end
  elseif charge ~= 0 then
    monster:remove_effect(effect_raising)
  end
  -- Get angry if nobody is around who we could revive, or who might die so that we could.
  monster.anger = monster:has_zombie_ally() and 5 or 100
  return false
end

return common.with_conditions(attacks, when)
