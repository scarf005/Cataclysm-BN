-- Special attacks of plants and fungi.

require("lua/monster_attacks/methods")
local common = require("lua/monster_attacks/common")
local one_in, fill = common.one_in, common.fill

local effect_fungus = EffectTypeId.new("fungus")
local mon_biollante = MonsterTypeId.new("mon_biollante")
local mon_creeper_hub = MonsterTypeId.new("mon_creeper_hub")
local mon_creeper_vine = MonsterTypeId.new("mon_creeper_vine")
local mon_fungal_hedgerow = MonsterTypeId.new("mon_fungal_hedgerow")
local mon_fungal_tendril = MonsterTypeId.new("mon_fungal_tendril")
local mon_fungal_wall = MonsterTypeId.new("mon_fungal_wall")
local mon_fungaloid = MonsterTypeId.new("mon_fungaloid")
local mon_triffid = MonsterTypeId.new("mon_triffid")
local trait_marloss = MutationBranchId.new("MARLOSS")
local trait_marloss_blue = MutationBranchId.new("MARLOSS_BLUE")
local trait_thresh_marloss = MutationBranchId.new("THRESH_MARLOSS")
local trait_thresh_mycus = MutationBranchId.new("THRESH_MYCUS")

local attacks = {}
---@type table<string, MonsterAttackConditions>
local when = {}

---@param id string
---@return TerIntId
local function ter(id) return TerId.new(id):int_id() end

---A plant grows through the creature on its tile.
---@param opts { target: Creature, player: string, npc: string }
function Monster:pierce(opts)
  local part = common.part_hit_from_below()
  local name = gapi.body_part_name_accusative(part)
  opts.target:add_msg({ type = MsgType.bad, player = fill(opts.player, name), npc = fill(opts.npc, name) })
  opts.target:hurt_part({ source = self, part = part, type = DamageType.DT_STAB, amount = gapi.rng(10, 30) })
end

-- Artifacts run this too, with a monster of no type at the place of their user.
---@param params MonsterAttackParams
function attacks.GROWPLANTS(params)
  local monster = params.monster
  local map = gapi.get_map()
  local young_tree, underbrush = ter("t_tree_young"), ter("t_underbrush")
  for _, p in ipairs(map:points_in_radius(monster:get_pos_ms(), 3)) do
    local ground = map:get_ter_at(p)
    -- Only natural, dirtlike terrain or trees
    if ground:obj():is_diggable() or map:has_ter_flag_at("TREE", p) or ground == young_tree then
      if map:is_bashable(p) and one_in(3) then
        -- Destroy everything and make the ground fertile
        map:destroy(p)
        map:set_ter_at(p, ter("t_dirtmound"))
      elseif one_in(4) then
        local critter = gapi.get_creature_at(p)
        -- Don't grow under friends (and self)
        if not critter or monster:attitude_to(critter) ~= Attitude.Friendly then
          map:set_ter_at(p, young_tree)
          if critter and not critter:uncanny_dodge() then
            monster:pierce({
              target = critter,
              --~ %s is bodypart name in accusative.
              player = locale.gettext("A tree bursts forth from the earth and pierces your %s!"),
              --~ %s is bodypart name in accusative.
              npc = locale.gettext("A tree bursts forth from the earth and pierces <npcname>'s %s!"),
            })
          end
        end
      elseif one_in(3) then
        map:set_ter_at(p, underbrush)
      end
    end
  end

  -- 1 in 5 chance of making existing vegetation grow larger
  if not one_in(5) then return true end
  for _, p in ipairs(map:points_in_radius(monster:get_pos_ms(), 5)) do
    local plant = map:get_ter_at(p)
    if plant == young_tree or plant == underbrush then
      local critter = gapi.get_creature_at(p)
      if critter and monster:attitude_to(critter) == Attitude.Friendly then
        -- Leave the terrain below friends (and self)
      elseif plant == young_tree then
        -- TODO: Make this deal damage too - young tree can be walked on, tree can't
        map:set_ter_at(p, ter("t_tree"))
      else
        map:set_ter_at(p, young_tree)
        if critter and not critter:uncanny_dodge() then
          monster:pierce({
            target = critter,
            --~ %s is bodypart name in accusative.
            player = locale.gettext("The underbrush beneath your feet grows and pierces your %s!"),
            --~ %s is bodypart name in accusative.
            npc = locale.gettext("Underbrush grows into a tree, and it pierces <npcname>'s %s!"),
          })
        end
      end
    end
  end
  return true
end

-- A vine lashes out at what is next to it, or else spreads. Its move target is its hub.
---@param params MonsterAttackParams
function attacks.VINE(params)
  local monster = params.monster
  local map = gapi.get_map()
  local pos, hub_pos = monster:get_pos_ms(), monster:move_target()
  if map:is_inbounds(hub_pos) then
    local hub = gapi.get_monster_at(hub_pos)
    -- TODO: Should probably die instead.
    if not hub or hub:get_type() ~= mon_creeper_hub then return true end
  end
  monster:mod_moves(-100)
  local neighbors = 0
  for _, p in ipairs(map:points_in_radius(pos, 1)) do
    local critter = gapi.get_creature_at(p)
    if critter and monster:attitude_to(critter) == Attitude.Hostile then
      if critter:uncanny_dodge() then return true end
      local part = critter:get_random_body_part(false)
      local name, part_name = monster:name(1), gapi.body_part_name_accusative(part)
      critter:add_msg({
        type = MsgType.bad,
        --~ 1$s monster name(vine), 2$s bodypart in accusative
        player = fill(locale.gettext("The %1$s lashes your %2$s!"), name, part_name),
        npc = fill(locale.gettext("The %1$s lashes <npcname>'s %2$s!"), name, part_name),
      })
      local damage = DamageInstance.new(DamageType.DT_CUT, 8, 0, 1, 1)
      damage:add_damage(DamageType.DT_BASH, 8, 0, 1, 1)
      critter:deal_damage(monster, part, damage)
      critter:check_dead_state()
      monster:mod_moves(-100)
      return true
    end
    local neighbor = critter and critter:as_monster()
    if neighbor and neighbor:get_type() == mon_creeper_vine then neighbors = neighbors + 1 end
  end
  local from_hub = common.tile_distance(pos, hub_pos)
  if from_hub > 20 or neighbors > 5 or one_in(7 - neighbors) or not one_in(from_hub) then return true end
  local vine = gapi.place_critter_around(mon_creeper_vine, pos, 1)
  if vine then
    vine:make_ally(monster)
    vine:reset_special("VINE")
    vine:set_move_target(hub_pos)
  end
  return true
end

---@param params MonsterAttackParams
function attacks.TRIFFID_GROWTH(params)
  local monster = params.monster
  monster:show({ text = locale.gettext("The %s young triffid grows into an adult!"), type = MsgType.warning })
  monster:poly(mon_triffid)
  return false
end

-- The heart moves the walls of its grove, or raises triffids if the avatar is near.
---@param params MonsterAttackParams
function attacks.TRIFFID_HEARTBEAT(params)
  local monster = params.monster
  local map = gapi.get_map()
  local you = gapi.get_avatar()
  local pos, your_pos = monster:get_pos_ms(), you:get_pos_ms()
  gapi.sound({
    pos = pos,
    volume = "70 dB",
    category = "movement",
    text = locale.gettext("thu-THUMP."),
    id = "misc",
    variant = "heartbeat",
    movement = true,
    source = monster,
  })
  monster:mod_moves(-300)
  -- TODO: when friendly: open a way to the stairs, don't spawn monsters
  if monster.friendly ~= 0 then return true end
  -- Maybe remove this and allow spawning monsters above?
  if your_pos.z ~= pos.z then return true end

  local function has_route()
    local route = map:route({
      from = your_pos,
      to = pos,
      bash_strength = 10,
      max_dist = 20,
      max_length = 50,
      climb_stairs = false,
    })
    return #route > 0
  end
  if monster:tiles_to(you) <= 5 or not has_route() then
    -- The player is close enough for a fight!  Spawn a monster in (about) every second surrounding tile.
    for _ = 1, 4 do
      local triffid = gapi.place_critter_around(mon_triffid, pos, 1)
      if triffid then triffid:make_ally(monster) end
    end
    return true
  end

  local root_wall, dirt = ter("t_root_wall"), ter("t_dirt")
  gapi.add_msg(MsgType.warning, locale.gettext("The root walls creak around you."))
  for _, p in ipairs(map:points_in_radius(pos, 3)) do
    if gapi.is_empty(p) and one_in(4) then
      map:set_ter_at(p, root_wall)
    elseif map:get_ter_at(p) == root_wall and one_in(10) then
      map:set_ter_at(p, dirt)
    end
  end
  -- Open blank tiles as long as there's no possible route
  local tries = 0
  while not has_route() and tries < 20 do
    local x = gapi.rng(your_pos.x, pos.x - 3)
    local y = gapi.rng(your_pos.y, pos.y - 3)
    local p = TripointBubMs.new(x, y, pos.z)
    tries = tries + 1
    map:set_ter_at(p, dirt)
    if
      common.tile_distance(p, your_pos) > 3
      and gapi.count_creatures() < 30
      and not gapi.get_creature_at(p)
      and one_in(20)
    then
      local plant = mon_triffid
      if one_in(4) then
        plant = mon_creeper_hub
      elseif one_in(3) then
        plant = mon_biollante
      end
      monster:raise_ally({ id = plant, pos = p })
    end
  end
  return true
end

---@param params MonsterAttackParams
function attacks.FUNGUS_GROWTH(params)
  local monster = params.monster
  monster:show({ text = locale.gettext("The %s grows into an adult!"), type = MsgType.warning })
  monster:poly(mon_fungaloid)
  return false
end

---Whether the Mycus takes the avatar for one of its own.
---@return boolean
function Character:is_mycus() return self:has_trait(trait_thresh_marloss) or self:has_trait(trait_thresh_mycus) end

---Whether the Mycus expects the avatar to join it.
---@return boolean
function Character:is_awaited_by_mycus()
  return self:has_trait(trait_marloss) and self:has_trait(trait_marloss_blue) and not self:crossed_threshold()
end

---Grows fungi on all tiles around the monster and throws the avatar off them. Returns whether one grew.
---@param opts { id: MonsterTypeId, shoved: string }
---@return boolean
function Monster:grow_ring(opts)
  local you = gapi.get_avatar()
  local pos = self:get_pos_ms()
  local grew, push = false, false
  for _, p in ipairs(gapi.get_map():points_in_radius(pos, 1)) do
    if you:get_pos_ms() == p then push = true end
    if self:raise_ally({ id = opts.id, pos = p }) then grew = true end
  end
  if push then
    gapi.add_msg(MsgType.bad, opts.shoved)
    gapi.fling_creature(you, gapi.angle_to(pos, you:get_pos_ms()), gapi.rng(10, 50), false)
  end
  return grew
end

---@param params MonsterAttackParams
function attacks.FUNGUS_SPROUT(params)
  params.monster:grow_ring({ id = mon_fungal_wall, shoved = locale.gettext("You're shoved away as a fungal wall grows!") })
  return true
end

---Drives a point of the monster into the target. Returns the damage and the name of the body part.
---@param opts { target: Creature, type: DamageType, min: integer, max: integer }
---@return integer damage
---@return string part_name
---@return BodyPartTypeIntId part
function Monster:stab(opts)
  local part = opts.target:get_random_body_part(false)
  local amount = gapi.rng(opts.min, opts.max)
  local damage = opts.target:hurt_part({ source = self, part = part, type = opts.type, amount = amount })
  return damage, gapi.body_part_name_accusative(part), part
end

when.FUNGUS_INJECT = { avatar_within = 1 }
---@param params MonsterAttackParams
function attacks.FUNGUS_INJECT(params)
  local monster = params.monster
  local you = gapi.get_avatar()
  if you:is_mycus() then
    monster.friendly = 1
    return true
  end
  local name = monster:name(1)
  if you:is_awaited_by_mycus() then
    gapi.add_msg(MsgType.info, fill(locale.gettext("The %s seems to wave you toward the tower…"), name))
    monster.anger = 0
    return true
  end
  -- TODO: attack other creatures, not just the avatar
  if monster.friendly ~= 0 then return true end
  gapi.add_msg(MsgType.warning, fill(locale.gettext("The %s jabs at you with a needlelike point!"), name))
  monster:mod_moves(-150)
  if monster:is_dodged_by(you) then return true end

  local damage, part_name, part = monster:stab({ target = you, type = DamageType.DT_CUT, min = 5, max = 11 })
  if damage > 0 then
    --~ 1$s is monster name, 2$s bodypart in accusative
    gapi.add_msg(MsgType.bad, fill(locale.gettext("The %1$s sinks its point into your %2$s!"), name, part_name))
    if one_in(10 - damage) then
      you:add_effect(effect_fungus, TimeDuration.from_minutes(10))
      gapi.add_msg(MsgType.warning, locale.gettext("You feel thousands of live spores pumping into you…"))
    end
  else
    --~ 1$s is monster name, 2$s bodypart in accusative
    gapi.add_msg(fill(locale.gettext("The %1$s strikes your %2$s, but your armor protects you."), name, part_name))
  end
  you:on_hit(monster, part)
  you:check_dead_state()
  return true
end

---@param params MonsterAttackParams
function attacks.FUNGUS_BRISTLE(params)
  local monster = params.monster
  local you = gapi.get_avatar()
  if you:is_mycus() then monster.friendly = 1 end
  local name = monster:name(1)
  if you:is_awaited_by_mycus() and monster:tiles_to(you) < 6 then
    gapi.add_msg(MsgType.info, fill(locale.gettext("The %s recedes, as if anticipating your arrival…"), name))
    monster:vanish()
    return true
  end
  local target = monster:attack_target()
  if not target or not monster:can_strike(target) then return false end
  gapi.add_msg(
    target:is_avatar() and MsgType.warning or MsgType.neutral,
    fill(
      locale.gettext("%1$s swipes at %2$s with a barbed tendril!"),
      monster:disp_name(false, true),
      target:disp_name(false, false)
    )
  )
  monster:mod_moves(-150)
  if monster:is_dodged_by(target) then return true end

  local damage, part_name, part = monster:stab({ target = target, type = DamageType.DT_CUT, min = 7, max = 16 })
  if damage > 0 then
    target:add_msg({
      type = MsgType.bad,
      --~ 1$s is monster name, 2$s bodypart in accusative
      player = fill(locale.gettext("The %1$s sinks several needlelike barbs into your %2$s!"), name, part_name),
    })
    if one_in(15 - damage) then
      target:add_effect(effect_fungus, TimeDuration.from_minutes(20))
      target:add_msg({
        type = MsgType.warning,
        player = locale.gettext("You feel thousands of live spores pumping into you…"),
      })
    end
  else
    target:add_msg({
      --~ 1$s is monster name, 2$s bodypart in accusative
      player = fill(locale.gettext("The %1$s slashes your %2$s, but your armor protects you."), name, part_name),
    })
  end
  target:on_hit(monster, part)
  return true
end

---The tower turns a willing avatar into a part of the Mycus.
---@param you Avatar
function Monster:open_gateway(you)
  gapi.add_msg(
    MsgType.warning,
    fill(locale.gettext("The %s works several tendrils into your arms, legs, torso, and even neck…"), self:name(1))
  )
  you:hurtall(1, self, true)
  gapi.add_msg(
    MsgType.warning,
    locale.gettext("You see a clear golden liquid pump through the tendrils--and then lose consciousness.")
  )
  you:unset_mutation(trait_marloss)
  you:unset_mutation(trait_marloss_blue)
  you:set_mutation(trait_thresh_marloss)
  -- We only show you the door.  You walk through it on your own.
  gapi.get_map():set_ter_at(you:get_pos_ms(), ter("t_marloss"))
  gapi.remember("shown_gateway")
  gapi.add_msg(
    MsgType.good,
    locale.gettext("You wake up in a marloss bush.  Almost *cradled* in it, actually, as though it grew there for you.")
  )
  gapi.add_msg(
    MsgType.good,
    --~ Beginning to hear the Mycus while conscious: this is it speaking
    locale.gettext(
      "assistance, on an arduous quest.  unity.  together we have reached the door.  now to pass through…"
    )
  )
end

when.FUNGUS_FORTIFY = { friendly = false }
---@param params MonsterAttackParams
function attacks.FUNGUS_FORTIFY(params)
  local monster = params.monster
  local you = gapi.get_avatar()
  local name = monster:name(1)
  -- No nifty support effects for the Mycus.  Yet.  This lets it rebuild hedges.
  local peaceful = you:is_mycus()
  if not peaceful and you:is_awaited_by_mycus() then
    -- You have the other two.  Is it really necessary for us to fight?
    gapi.add_msg(
      MsgType.info,
      fill(locale.gettext("The %s spreads its tendrils.  It seems as though it's expecting you…"), name)
    )
    peaceful = true
    if monster:tiles_to(you) < 3 then
      if gapi.query_yn(locale.gettext("The tower extends and aims several tendrils from its depths.  Hold still?")) then
        monster:open_gateway(you)
        return true
      end
      peaceful = false -- You declined the offer.  Fight!
    end
  end

  local fortified = monster:grow_ring({ id = mon_fungal_hedgerow, shoved = locale.gettext("You're shoved away as a fungal hedgerow grows!") })
  if fortified or peaceful then return true end

  -- TODO: De-playerize the whole block
  local dist = monster:tiles_to(you)
  if dist >= 12 then return false end
  if dist > 3 then
    -- Oops, can't reach. ):
    -- How's about we spawn more tendrils? :)
    -- Aimed at the player, too?  Sure!
    local dx = gapi.rng(-1, 1)
    local dy = gapi.rng(-1, 1)
    if dx == 0 and dy == 0 and not you:uncanny_dodge() then
      local part = common.part_hit_from_below()
      gapi.add_msg(
        MsgType.bad,
        fill(
          --~ %s is bodypart name in accusative.
          locale.gettext("A fungal tendril bursts forth from the earth and pierces your %s!"),
          gapi.body_part_name_accusative(part)
        )
      )
      you:hurt_part({ source = monster, part = part, type = DamageType.DT_CUT, amount = gapi.rng(5, 11) })
      you:check_dead_state()
      -- Probably doesn't have spores available *just* yet.  Let's be nice.
    else
      local tendril = gapi.place_critter_at(mon_fungal_tendril, you:get_pos_ms() + TripointRelMs.new(dx, dy, 0))
      if tendril then
        gapi.add_msg(MsgType.bad, locale.gettext("A fungal tendril bursts forth from the earth!"))
        tendril:make_ally(monster)
      end
    end
    return true
  end

  gapi.add_msg(
    MsgType.warning,
    fill(locale.gettext("The %s takes aim, and spears at you with a massive tendril!"), name)
  )
  monster:mod_moves(-150)
  if monster:is_dodged_by(you) then return true end

  -- TODO: 21 damage with no chance to critical isn't scary
  local damage, part_name, part = monster:stab({ target = you, type = DamageType.DT_STAB, min = 15, max = 21 })
  if damage > 0 then
    --~ 1$s is monster name, 2$s bodypart in accusative
    gapi.add_msg(MsgType.bad, fill(locale.gettext("The %1$s sinks its point into your %2$s!"), name, part_name))
    you:add_effect(effect_fungus, TimeDuration.from_minutes(40))
    gapi.add_msg(MsgType.warning, locale.gettext("You feel millions of live spores pumping into you…"))
  else
    --~ 1$s is monster name, 2$s bodypart in accusative
    gapi.add_msg(fill(locale.gettext("The %1$s strikes your %2$s, but your armor protects you."), name, part_name))
  end
  you:on_hit(monster, part)
  you:check_dead_state()
  return true
end

return common.with_conditions(attacks, when)
