-- What traps do, keyed by the `action` that trap JSON names.
-- Each returns true when the trap went off, and calls `finish_trap_at` for what the JSON says happens then.

local common = require("lua/examine_common")
local one_in = common.one_in

local effect_beartrap = EffectTypeId.new("beartrap")
local effect_heavysnare = EffectTypeId.new("heavysnare")
local effect_in_pit = EffectTypeId.new("in_pit")
local effect_lightsnare = EffectTypeId.new("lightsnare")
local effect_ridden = EffectTypeId.new("ridden")
local effect_slimed = EffectTypeId.new("slimed")
local mon_blob = MonsterTypeId.new("mon_blob")
local one_turn = TimeDuration.from_turns(1)
local species_robot = SpeciesTypeId.new("ROBOT")
local trait_web_rappel = MutationBranchId.new("WEB_RAPPEL")
local trait_wings_bird = MutationBranchId.new("WINGS_BIRD")
local trait_wings_butterfly = MutationBranchId.new("WINGS_BUTTERFLY")
local bio_shock_absorber = BionicDataId.new("bio_shock_absorber")

---Rounds towards zero.
---@param value number
---@return integer
local trunc = function(value) return value < 0 and math.ceil(value) or math.floor(value) end

---@return boolean
function Creature:is_tiny() return self:get_size() == MonsterSize.TINY end

---@param pos TripointBubMs
---@return boolean
local went_off = function(pos)
  gapi.get_map():finish_trap_at(pos)
  return true
end

---@class TrapSound
---@field pos TripointBubMs
---@field volume string Such as "60 dB".
---@field text string
---@field variant string Of the audio clips for traps.

---@param opts TrapSound
local sound = function(opts)
  gapi.sound({ pos = opts.pos, volume = opts.volume, category = "combat", text = opts.text, id = "trap", variant = opts.variant })
end

---@param part string
---@return BodyPartTypeIntId
local body_part = function(part) return BodyPartTypeId.new(part):int_id() end

---@param opts { part: string, damage: DamageInstance }
function Creature:damage_part(opts) self:deal_damage(nil, body_part(opts.part), opts.damage) end

---@param opts { type: DamageType, amount: number }
---@return DamageInstance
local damage_of = function(opts) return DamageInstance.new(opts.type, opts.amount, 0, 1, 1) end

---@param opts { low: integer, high: integer } Damage to each foot.
function Creature:cut_feet(opts)
  for _, part in ipairs({ "foot_l", "foot_r" }) do
    self:damage_part({ part = part, damage = damage_of({ type = DamageType.DT_CUT, amount = gapi.rng(opts.low, opts.high) }) })
  end
end

---Tells the avatar about the monster that it rides. `%s` in the text is its name.
---@param opts { type: MsgType, text: string }
function Creature:tell_rider(opts)
  if self:has_effect(effect_ridden) then gapi.add_msg(opts.type, string.format(opts.text, self:get_name())) end
end

---Slows down a monster, or the avatar who rides it.
function Creature:slow_mount() (self:has_effect(effect_ridden) and gapi.get_avatar() or self):mod_moves(-80) end

---@param part string
---@return string
local side_of = function(part) return part .. (one_in(2) and "_l" or "_r") end

---The part that a shot from a trap hits.
---@return string
local shot_part = function()
  local roll = gapi.rng(1, 10)
  if roll == 1 then return side_of("foot") end
  if roll <= 4 then return side_of("leg") end
  return roll <= 9 and "torso" or "head"
end

---@param pos TripointBubMs
---@return TripointBubMs?
local empty_tile_near = function(pos)
  local free = {}
  for _, tile in ipairs(gapi.get_map():points_in_radius(pos, 1)) do
    if gapi.is_empty(tile) then table.insert(free, tile) end
  end
  if #free > 0 then return free[gapi.rng(1, #free)] end
end

---@param opts { pos: TripointBubMs, item: string, charges: integer? }
local drop = function(opts)
  gapi.get_map():spawn_items({ pos = opts.pos, item = ItypeId.new(opts.item), count = 1, charges = opts.charges })
end

---@param pos TripointBubMs
local dig_pit = function(pos) gapi.get_map():set_ter_at(pos, TerId.new("t_pit"):int_id()) end

local actions = {}

---@param params TrapParams
function actions.bubble(params)
  local who = params.target
  if who then
    if who:is_tiny() then return false end
    who:add_msg({
      type = MsgType.warning,
      player = locale.gettext("You step on some bubble wrap!"),
      npc = locale.gettext("<npcname> steps on some bubble wrap!"),
    })
    who:tell_rider({ type = MsgType.warning, text = locale.gettext("Your %s steps on some bubble wrap!") })
  end
  gapi.sound({
    pos = params.pos,
    volume = "65 dB",
    category = "alarm",
    text = locale.gettext("Pop!"),
    id = "trap",
    variant = "bubble_wrap",
  })
  return went_off(params.pos)
end

---@param params TrapParams
function actions.glass(params)
  local who = params.target
  if who then
    if who:is_tiny() then return false end
    who:add_msg({
      type = MsgType.warning,
      player = locale.gettext("You step on some glass!"),
      npc = locale.gettext("<npcname> steps on some glass!"),
    })
    local damage = gapi.rng(-10, 10)
    if damage > 0 then
      if who:is_monster() then who:mod_moves(-80) end
      who:damage_part({ part = "foot_l", damage = damage_of({ type = DamageType.DT_CUT, amount = damage }) })
      who:damage_part({ part = "foot_r", damage = damage_of({ type = DamageType.DT_CUT, amount = damage }) })
      who:check_dead_state()
    end
  end
  gapi.add_msg(locale.gettext("The shards shatter!"))
  sound({ pos = params.pos, volume = "60 dB", text = locale.gettext("glass cracking!"), variant = "glass" })
  return went_off(params.pos)
end

---@param params TrapParams
function actions.cot(params)
  local who = params.target
  -- Haha, only monsters stumble over a cot, humans are smart.
  if not who or not who:is_monster() then return false end
  gapi.add_msg(MsgType.good, string.format(locale.gettext("The %s stumbles over the cot!"), who:get_name()))
  who:mod_moves(-100)
  return went_off(params.pos)
end

---@param params TrapParams
function actions.beartrap(params)
  local who = params.target
  if who and who:is_tiny() then return false end
  -- Loud, so that players hear if a trap they set nearby went off.
  sound({ pos = params.pos, volume = "80 dB", text = locale.gettext("SNAP!"), variant = "bear_trap" })
  if who then
    local part = side_of("leg")
    who:add_msg({
      type = MsgType.bad,
      player = locale.gettext("A bear trap closes on your foot!"),
      npc = locale.gettext("A bear trap closes on <npcname>'s foot!"),
    })
    who:tell_rider({ type = MsgType.warning, text = locale.gettext("Your %s is caught by a beartrap!") })
    who:add_effect(effect_beartrap, one_turn, BodyPartTypeId.new(part))
    local damage = damage_of({ type = DamageType.DT_BASH, amount = 12 })
    damage:add_damage(DamageType.DT_CUT, 18, 0, 1, 1)
    who:damage_part({ part = part, damage = damage })
    who:check_dead_state()
  else
    drop({ pos = params.pos, item = "beartrap" })
  end
  return went_off(params.pos)
end

---@param params TrapParams
function actions.board(params)
  local who = params.target
  if not who or who:is_tiny() then return false end
  who:add_msg({
    type = MsgType.bad,
    player = locale.gettext("You step on a spiked board!"),
    npc = locale.gettext("<npcname> steps on a spiked board!"),
  })
  if who:is_monster() then
    who:tell_rider({ type = MsgType.warning, text = locale.gettext("Your %s stepped on a spiked board!") })
    who:slow_mount()
    who:cut_feet({ low = 3, high = 5 })
  else
    who:cut_feet({ low = 6, high = 10 })
  end
  who:check_dead_state()
  return went_off(params.pos)
end

---@param params TrapParams
function actions.caltrops(params)
  local who = params.target
  if not who or who:is_tiny() then return false end
  who:add_msg({
    type = MsgType.bad,
    player = locale.gettext("You step on a sharp metal caltrop!"),
    npc = locale.gettext("<npcname> steps on a sharp metal caltrop!"),
  })
  if who:is_monster() then
    who:tell_rider({ type = MsgType.warning, text = locale.gettext("Your %s steps on a sharp metal caltrop!") })
    who:slow_mount()
  end
  who:cut_feet({ low = 9, high = who:is_monster() and 15 or 30 })
  who:check_dead_state()
  return went_off(params.pos)
end

---@param params TrapParams
function actions.caltrops_glass(params)
  local who = params.target
  if not who or who:is_tiny() then return false end
  who:add_msg({
    type = MsgType.bad,
    player = locale.gettext("You step on a sharp glass caltrop!"),
    npc = locale.gettext("<npcname> steps on a sharp glass caltrop!"),
  })
  if who:is_monster() then who:mod_moves(-80) end
  who:cut_feet({ low = 9, high = who:is_monster() and 15 or 30 })
  who:check_dead_state()
  if gapi.get_avatar():sees(params.pos) then
    gapi.add_msg(locale.gettext("The shards shatter!"))
    sound({ pos = params.pos, volume = "60 dB", text = locale.gettext("glass cracking!"), variant = "glass_caltrops" })
  end
  return went_off(params.pos)
end

---@param params TrapParams
function actions.tripwire(params)
  local who = params.target
  if not who or who:is_tiny() then return false end
  who:add_msg({
    type = MsgType.bad,
    player = locale.gettext("You trip over a tripwire!"),
    npc = locale.gettext("<npcname> trips over a tripwire!"),
  })
  local monster, person = who:as_monster(), who:as_character()
  if monster then
    if monster:has_effect(effect_ridden) then
      local you = gapi.get_avatar()
      who:tell_rider({ type = MsgType.bad, text = locale.gettext("Your %s trips over a tripwire!") })
      local tile = empty_tile_near(params.pos)
      if tile then
        you:set_pos_ms(tile)
        -- Moving the avatar can shift the map, which changes the coordinates of the tile.
        monster:set_pos_ms(you:get_pos_ms())
      end
      you:mod_moves(-150)
    else
      monster:stumble()
    end
    if gapi.rng(0, 10) > monster:get_dodge() then who:damage_part({ part = "torso", damage = damage_of({ type = DamageType.DT_TRUE, amount = gapi.rng(1, 4) }) }) end
  elseif person then
    local tile = empty_tile_near(params.pos)
    if tile then person:set_pos_ms(tile) end
    person:mod_moves(-150)
    if not person:is_mounted() and gapi.rng(5, 20) > person.dex_cur then person:hurtall(gapi.rng(1, 4), nil, true) end
  end
  who:check_dead_state()
  return went_off(params.pos)
end

---A shot at a person. Returns whether it hit.
---@param opts { dodged: boolean, roll_damage: (fun(): DamageInstance), shots: integer }
---@return boolean
function Character:take_trap_shot(opts)
  if opts.dodged then
    self:add_msg({
      type = MsgType.neutral,
      player = locale.gettext("You dodge the shot!"),
      npc = locale.gettext("<npcname> dodges the shot!"),
    })
    return false
  end
  local part = shot_part()
  --~ %s is bodypart
  self:add_msg({
    type = MsgType.bad,
    player = string.format(locale.gettext("Your %s is hit!"), gapi.body_part_name(body_part(part))),
  })
  for _ = 1, opts.shots do
    self:damage_part({ part = part, damage = opts.roll_damage() })
  end
  return true
end

local bolt_damage = function() return damage_of({ type = DamageType.DT_STAB, amount = gapi.rng(30, 45) }) end

-- Could be slugs or shot, so the damage is generic.
local shell_damage = function() return DamageInstance.new(DamageType.DT_BULLET, gapi.rng(60, 80), 0, 1.5, 1) end

---@param params TrapParams
function actions.crossbow(params)
  local who = params.target
  local hit = false
  if who then
    who:tell_rider({ type = MsgType.neutral, text = locale.gettext("Your %s triggers a crossbow trap.") })
    who:add_msg({
      type = MsgType.neutral,
      player = locale.gettext("You trigger a crossbow trap!"),
      npc = locale.gettext("<npcname> triggers a crossbow trap!"),
    })
    local person = who:as_character()
    if person then
      hit = person:take_trap_shot({
        dodged = one_in(4) or gapi.rng(8, 20) <= person:get_dodge(),
        roll_damage = bolt_damage,
        shots = 1,
      })
    else
      local seen = gapi.get_avatar():sees(who)
      local chance = {
        [MonsterSize.TINY] = 50,
        [MonsterSize.SMALL] = 8,
        [MonsterSize.MEDIUM] = 6,
        [MonsterSize.LARGE] = 4,
        [MonsterSize.HUGE] = 1,
      }
      hit = one_in(chance[who:get_size()])
      if hit then
        if seen then gapi.add_msg(MsgType.bad, string.format(locale.gettext("A bolt shoots out and hits the %s!"), who:get_name())) end
        who:damage_part({ part = "torso", damage = bolt_damage() })
      elseif seen then
        gapi.add_msg(MsgType.neutral, string.format(locale.gettext("A bolt shoots out, but misses the %s."), who:get_name()))
      end
    end
  end
  -- A bolt that hits can break.  `trigger_items` in JSON cannot be random yet.
  local broken = hit and one_in(10)
  if who then who:check_dead_state() end
  if not broken then drop({ pos = params.pos, item = "bolt_steel", charges = 1 }) end
  return went_off(params.pos)
end

---@param params TrapParams
function actions.shotgun(params)
  local who = params.target
  gapi.sound({
    pos = params.pos,
    volume = "160 dB",
    category = "combat",
    text = locale.gettext("Kerblam!"),
    id = "fire_gun",
    variant = params.trap == "tr_shotgun_1" and "shotgun_s" or "shotgun_d",
  })
  if who then
    -- Both barrels are two separate attacks.
    local shots = params.trap == "tr_shotgun_2" and 2 or 1
    who:tell_rider({ type = MsgType.neutral, text = locale.gettext("Your %s triggers a shotgun trap!") })
    who:add_msg({
      type = MsgType.neutral,
      player = locale.gettext("You trigger a shotgun trap!"),
      npc = locale.gettext("<npcname> triggers a shotgun trap!"),
    })
    local person = who:as_character()
    if person then
      person:take_trap_shot({ dodged = gapi.rng(5, 50) <= person:get_dodge(), roll_damage = shell_damage, shots = shots })
    else
      if gapi.get_avatar():sees(who) then
        gapi.add_msg(MsgType.bad, string.format(locale.gettext("A shotgun fires and hits the %s!"), who:get_name()))
      end
      for _ = 1, shots do
        who:damage_part({ part = "torso", damage = shell_damage() })
      end
    end
    who:check_dead_state()
  end
  return went_off(params.pos)
end

---@param params TrapParams
function actions.blade(params)
  local who = params.target
  if not who then return false end
  who:tell_rider({ type = MsgType.bad, text = locale.gettext("A blade swings out and hacks your %s!") })
  who:add_msg({
    type = MsgType.bad,
    player = locale.gettext("A blade swings out and hacks your torso!"),
    npc = locale.gettext("A blade swings out and hacks <npcname>s torso!"),
  })
  local damage = damage_of({ type = DamageType.DT_BASH, amount = 12 })
  damage:add_damage(DamageType.DT_CUT, 30, 0, 1, 1)
  who:damage_part({ part = "torso", damage = damage })
  who:check_dead_state()
  return went_off(params.pos)
end

---@param params TrapParams
function actions.snare_light(params)
  local who = params.target
  sound({ pos = params.pos, volume = "40 dB", text = locale.gettext("Snap!"), variant = "snare" })
  if not who then return false end
  local part = side_of("leg")
  who:tell_rider({ type = MsgType.bad, text = locale.gettext("A snare closes on your %s's leg!") })
  who:add_msg({
    type = MsgType.bad,
    player = locale.gettext("A snare closes on your leg."),
    npc = locale.gettext("A snare closes on <npcname>s leg."),
  })
  who:add_effect(effect_lightsnare, one_turn, BodyPartTypeId.new(part))
  if who:is_monster() and who:is_tiny() then who:damage_part({ part = part, damage = damage_of({ type = DamageType.DT_BASH, amount = 10 }) }) end
  who:check_dead_state()
  return went_off(params.pos)
end

---@param params TrapParams
function actions.snare_heavy(params)
  local who = params.target
  sound({ pos = params.pos, volume = "50 dB", text = locale.gettext("Snap!"), variant = "snare" })
  if not who then return false end
  local part = side_of("leg")
  local part_name = gapi.body_part_name_accusative(body_part(part))
  who:tell_rider({ type = MsgType.bad, text = locale.gettext("A snare closes on your %s's leg!") })
  --~ %s is bodypart name in accusative.
  who:add_msg({
    type = MsgType.bad,
    player = string.format(locale.gettext("A snare closes on your %s."), part_name),
    npc = string.format(locale.gettext("A snare closes on <npcname>s %s."), part_name),
  })
  who:add_effect(effect_heavysnare, one_turn, BodyPartTypeId.new(part))
  local damage = 10
  if who:is_monster() then
    local size = who:get_size()
    if who:is_tiny() or size == MonsterSize.SMALL then
      damage = 20
    elseif size ~= MonsterSize.MEDIUM then
      damage = 0
    end
  end
  who:damage_part({ part = part, damage = damage_of({ type = DamageType.DT_BASH, amount = damage }) })
  who:check_dead_state()
  return went_off(params.pos)
end

---@param pos TripointBubMs
local grenade_blast = function(pos)
  gapi.explosion({ pos = pos, damage = 40, radius = 3, fragment_damage = 80, fragment_range = 6, fragment_armor_mult = 3 })
end

---@param params TrapParams
function actions.landmine(params)
  local who = params.target
  if who then
    -- tiny animals are too light to trigger land mines
    if who:is_tiny() then return false end
    who:add_msg({
      type = MsgType.bad,
      player = locale.gettext("You trigger a land mine!"),
      npc = locale.gettext("<npcname> triggers a land mine!"),
    })
  end
  grenade_blast(params.pos)
  return went_off(params.pos)
end

---@param params TrapParams
function actions.boobytrap(params)
  local who = params.target
  if who then
    who:add_msg({
      type = MsgType.bad,
      player = locale.gettext("You trigger a booby trap!"),
      npc = locale.gettext("<npcname> triggers a booby trap!"),
    })
  end
  grenade_blast(params.pos)
  return went_off(params.pos)
end

---@param params TrapParams
function actions.telepad(params)
  local who, pos = params.target, params.pos
  gapi.sound({
    pos = pos,
    volume = "70 dB",
    category = "movement",
    --~ the sound of a telepad functioning
    text = locale.gettext("vvrrrRRMM*POP!*"),
    id = "trap",
    variant = "teleport",
    movement = true,
  })
  if not who then return false end
  if who:is_avatar() then
    gapi.add_msg(MsgType.warning, locale.gettext("The air shimmers around you…"))
  elseif gapi.get_avatar():sees(pos) then
    gapi.add_msg(string.format(locale.gettext("The air shimmers around %s…"), who:disp_name(false, false)))
  end
  -- Before the jump, which can move the map.
  went_off(pos)
  who:teleport()
  return true
end

-- TODO: make this do something unique and interesting
actions.portal = actions.telepad

---@param params TrapParams
function actions.goo(params)
  local who = params.target
  if not who then return false end
  who:add_msg({
    type = MsgType.bad,
    player = locale.gettext("You step in a puddle of thick goo."),
    npc = locale.gettext("<npcname> steps in a puddle of thick goo."),
  })
  local monster = who:as_monster()
  if not monster then
    for _, part in ipairs({ "foot_l", "foot_r" }) do
      who:add_env_effect({
        effect = effect_slimed,
        part = BodyPartTypeId.new(part),
        strength = 6,
        duration = TimeDuration.from_minutes(2),
      })
    end
    if one_in(3) then
      who:add_msg({ type = MsgType.bad, player = locale.gettext("The acidic goo eats away at your feet.") })
      who:cut_feet({ low = 5, high = 5 })
      who:check_dead_state()
    end
    return went_off(params.pos)
  end
  if monster:has_effect(effect_ridden) then gapi.get_avatar():forced_dismount() end
  if monster:get_type() == mon_blob then
    monster:set_speed_base(monster:get_speed_base() + 15)
    monster:set_hp(monster:get_speed())
  elseif monster:in_species(species_robot) then
    monster:set_speed_base(monster:get_speed_base() - 15)
  else
    monster:poly(mon_blob)
    monster:set_hp(monster:get_speed())
  end
  return went_off(params.pos)
end

function Creature:dissect_alive()
  for _, cut in ipairs({
    { "head", 15 },
    { "torso", 20 },
    { "arm_r", 12 },
    { "arm_l", 12 },
    { "hand_r", 10 },
    { "hand_l", 10 },
    { "leg_r", 12 },
    { "leg_r", 12 },
    { "foot_l", 10 },
    { "foot_r", 10 },
  }) do
    self:damage_part({ part = cut[1], damage = damage_of({ type = DamageType.DT_CUT, amount = cut[2] }) })
  end
end

---@param params TrapParams
function actions.dissector(params)
  local who, pos = params.target, params.pos
  if not who then return false end
  local you = gapi.get_avatar()
  if who:is_monster() then
    if who:in_species(species_robot) then
      gapi.sound({
        pos = pos,
        volume = "60 dB",
        category = "electronic_speech",
        text = locale.gettext("BEEPBOOP!  Please remove non-organic object."),
        id = "speech",
        variant = "robot",
      })
      local text = locale.gettext("The dissector lights up, and shuts down.")
      who:add_msg({ type = MsgType.bad, player = text, npc = text })
      return false
    end
    local rider = who:has_effect(effect_ridden) and gapi.get_character_at(who:get_pos_ms())
    if rider then
      rider:dissect_alive()
      if you:sees(pos) then
        rider:add_msg({
          type = MsgType.bad,
          player = locale.gettext("Electrical beams emit from the floor and slice your flesh!"),
          npc = locale.gettext("Electrical beams emit from the floor and slice <npcname>s flesh!"),
        })
      end
      rider:check_dead_state()
    end
  end
  --~ the sound of a dissector dissecting
  sound({ pos = pos, volume = "70 dB", text = locale.gettext("BRZZZAP"), variant = "dissector" })
  if you:sees(pos) then
    gapi.add_msg(MsgType.bad, string.format(locale.gettext("Electrical beams emit from the floor and slice the %s!"), who:get_name()))
  end
  who:dissect_alive()
  who:check_dead_state()
  return went_off(pos)
end

---How hard a fall into a pit is, from 0 to 1. The bodies of ten zombies fill it, and a fall no longer hurts.
---@param pos TripointBubMs
---@return number
local pit_effectiveness = function(pos)
  local corpses = 0
  for _, item in ipairs(gapi.get_map():get_items_at(pos):items()) do
    if item:is_corpse() then corpses = corpses + item:volume():to_milliliter() end
  end
  return corpses < 625000 and 1 or 0
end

---A fall from a ledge also tells the avatar about nearby NPCs.
---@param ledge? boolean
---@return boolean
function Character:lands_softly(ledge)
  if self:has_trait(trait_wings_bird) or one_in(2) and self:has_trait(trait_wings_butterfly) then
    self:add_msg({ type = MsgType.neutral, player = locale.gettext("You flap your wings and flutter down gracefully."),
      npc = ledge and locale.gettext("<npcname> flaps their wings and flutters down gracefully.") or nil })
  elseif self:has_trait(trait_web_rappel) then
    self:add_msg({ type = MsgType.neutral, player = locale.gettext("You quickly spin a line of silk and rappel down."),
      npc = ledge and locale.gettext("<npcname> quickly spins a line of silk and rappels down.") or nil })
  elseif self:has_active_bionic(bio_shock_absorber) then
    self:add_msg({
      type = MsgType.info,
      player = locale.gettext("You hit the ground hard, but your shock absorbers handle the impact admirably!"),
    })
  else
    return false
  end
  return true
end

function Creature:throw_rider()
  if not self:has_effect(effect_ridden) then return end
  self:tell_rider({ type = MsgType.bad, text = locale.gettext("Your %s falls into a pit!") })
  gapi.get_avatar():forced_dismount()
end

---@param params TrapParams
function actions.pit(params)
  local who = params.target
  if not who or who:is_tiny() then return false end
  local effectiveness = pit_effectiveness(params.pos)
  who:add_msg({
    type = MsgType.bad,
    player = locale.gettext("You fall in a pit!"),
    npc = locale.gettext("<npcname> falls in a pit!"),
  })
  who:add_effect(effect_in_pit, one_turn)
  local person = who:as_character()
  if not person then
    who:throw_rider()
    for _, part in ipairs({ "leg_l", "leg_r" }) do
      who:damage_part({ part = part, damage = damage_of({ type = DamageType.DT_BASH, amount = effectiveness * gapi.rng(10, 20) }) })
    end
  elseif not person:lands_softly() then
    local dodge = trunc(person:get_dodge())
    local damage = trunc(effectiveness * gapi.rng(10, 20) - gapi.rng(dodge, dodge * 5))
    if damage > 0 then
      person:add_msg({ type = MsgType.bad, player = locale.gettext("You hurt yourself!") })
      person:hurtall(gapi.rng(damage // 2, damage), person, true)
      for _, part in ipairs({ "leg_l", "leg_r" }) do
        person:damage_part({ part = part, damage = damage_of({ type = DamageType.DT_BASH, amount = damage }) })
      end
    else
      person:add_msg({ type = MsgType.neutral, player = locale.gettext("You land nimbly.") })
    end
  end
  who:check_dead_state()
  return went_off(params.pos)
end

---@class SharpPit
---@field low integer Least damage to a person.
---@field high integer
---@field parts string[] What the pit hits, one time in ten each.  The torso otherwise.
---@field avoided string
---@field hit string
---@field break_chance integer
---@field broken string
---@field debris string
---@field pieces integer

---What both kinds of pit with something sharp in it do.
---@param params TrapParams
---@param pit SharpPit
---@return boolean
local fall_on = function(params, pit)
  local who, pos = assert(params.target), params.pos
  who:add_effect(effect_in_pit, one_turn)
  local person = who:as_character()
  if person then
    local dodge = trunc(person:get_dodge())
    local damage = trunc(pit_effectiveness(pos) * gapi.rng(pit.low, pit.high))
    if not person:lands_softly() then
      if damage == 0 or gapi.rng(5, 30) < dodge then
        person:add_msg({ type = MsgType.neutral, player = pit.avoided })
      else
        local part = pit.parts[gapi.rng(1, 10)] or "torso"
        person:add_msg({ type = MsgType.bad, player = string.format(pit.hit, gapi.body_part_name_accusative(body_part(part))) })
        person:damage_part({ part = part, damage = damage_of({ type = DamageType.DT_CUT, amount = damage }) })
      end
    end
  else
    who:throw_rider()
    who:damage_part({ part = "torso", damage = damage_of({ type = DamageType.DT_CUT, amount = gapi.rng(20, 50) }) })
  end
  who:check_dead_state()
  if one_in(pit.break_chance) then
    if gapi.get_avatar():sees(pos) then gapi.add_msg(pit.broken) end
    dig_pit(pos)
    for _ = 1, pit.pieces do
      if one_in(3) then drop({ pos = pos, item = pit.debris }) end
    end
  end
  return went_off(pos)
end

---@param params TrapParams
function actions.pit_spikes(params)
  local who = params.target
  if not who or who:is_tiny() then return false end
  who:add_msg({
    type = MsgType.bad,
    player = locale.gettext("You fall in a spiked pit!"),
    npc = locale.gettext("<npcname> falls in a spiked pit!"),
  })
  return fall_on(params, {
    low = 20,
    high = 50,
    parts = { "leg_l", "leg_r", "arm_l", "arm_r" },
    avoided = locale.gettext("You avoid the spikes within."),
    hit = locale.gettext("The spikes impale your %s!"),
    break_chance = 4,
    broken = locale.gettext("The spears break!"),
    debris = "pointy_stick",
    pieces = 4,
  })
end

---@param params TrapParams
function actions.pit_glass(params)
  local who = params.target
  if not who or who:is_tiny() then return false end
  who:add_msg({
    type = MsgType.bad,
    player = locale.gettext("You fall in a pit filled with glass shards!"),
    npc = locale.gettext("<npcname> falls in pit filled with glass shards!"),
  })
  return fall_on(params, {
    low = 15,
    high = 35,
    parts = { "leg_l", "leg_r", "arm_l", "arm_r", "foot_l", "foot_r" },
    avoided = locale.gettext("You avoid the glass shards within."),
    hit = locale.gettext("The glass shards slash your %s!"),
    break_chance = 5,
    broken = locale.gettext("The shards shatter!"),
    debris = "glass_shard",
    pieces = 20,
  })
end

---Heat damage of lava to a monster, by what it is made of.
---@return integer
function Monster:get_lava_damage()
  local made_of = function(...)
    for _, material in ipairs({ ... }) do
      if self:made_of(MaterialTypeId.new(material)) then return true end
    end
    return false
  end
  -- TODO: MATERIALS use fire resistance
  if made_of("kevlar", "steel") then return 5 end
  if made_of("stone") then return 15 end
  if self:get_type():obj().phase == Phase.liquid or made_of("paper", "powder", "wood", "cotton", "wool") then return 200 end
  if made_of("veggy") then return 80 end
  return made_of("flesh", "iflesh") and 50 or 30
end

---@param params TrapParams
function actions.lava(params)
  local who = params.target
  if not who then return false end
  who:add_msg({
    type = MsgType.bad,
    player = string.format(locale.gettext("The %s burns you horribly!"), params.name),
    npc = string.format(locale.gettext("The %s burns <npcname>!"), params.name),
  })
  local monster = who:as_monster()
  if monster then
    if monster:has_effect(effect_ridden) then
      gapi.add_msg(MsgType.bad, common.fill(locale.gettext("Your %1$s is burned by the %2$s!"), monster:get_name(), params.name))
    end
    who:damage_part({ part = "torso", damage = damage_of({ type = DamageType.DT_HEAT, amount = monster:get_lava_damage() }) })
  else
    for _, part in ipairs({ "foot_l", "foot_r", "leg_l", "leg_r" }) do
      who:damage_part({ part = part, damage = damage_of({ type = DamageType.DT_HEAT, amount = 20 }) })
    end
  end
  who:check_dead_state()
  return went_off(params.pos)
end

---Tries to get out of a sinkhole with something to throw.
---@param opts { item: string, difficulty: integer }
---@return boolean
function Character:climbs_out(opts)
  local map, pos = gapi.get_map(), self:get_pos_ms()
  local lose = function(text)
    self:add_msg({ type = MsgType.bad, player = text })
    self:use_amount(ItypeId.new(opts.item), 1)
    local x = gapi.rng(-1, 1)
    drop({ pos = pos + TripointRelMs.new(x, gapi.rng(-1, 1), 0), item = opts.item })
    return false
  end
  local skill = self:get_skill_level(SkillId.new("throw"))
  if gapi.rng(skill, skill + self.str_cur + self.dex_cur) < opts.difficulty then return lose(locale.gettext("You fail to attach it…")) end
  local safe = {}
  for _, tile in ipairs(map:points_in_radius(pos, 1)) do
    if map:is_passable(tile) and not map:is_obstructed_by_vehicle(pos, tile) and map:get_trap_at(tile):str_id():str() ~= "tr_pit" then
      table.insert(safe, tile)
    end
  end
  if #safe == 0 then return lose(locale.gettext("There's nowhere to pull yourself to, and you sink!")) end
  self:add_msg({
    type = MsgType.good,
    player = locale.gettext("You pull yourself to safety!"),
    npc = locale.gettext("<npcname> steps on a sinkhole, but manages to pull themselves to safety."),
  })
  self:set_pos_ms(safe[gapi.rng(1, #safe)])
  return true
end

---@return boolean
function Character:escapes_sinkhole()
  -- Don't ask NPCs - they always want to do the first thing that comes to their minds
  local uses = function(item, question)
    return self:has_item_with_id(ItypeId.new(item), false) and (not self:is_avatar() or gapi.query_yn(question))
  end
  if uses("grapnel", locale.gettext("You step into a sinkhole!  Throw your grappling hook out to try to catch something?")) then
    return self:climbs_out({ item = "grapnel", difficulty = 6 })
  elseif uses("bullwhip", locale.gettext("You step into a sinkhole!  Throw your whip out to try and snag something?")) then
    return self:climbs_out({ item = "bullwhip", difficulty = 8 })
  elseif uses("rope_30", locale.gettext("You step into a sinkhole!  Throw your rope out to try to catch something?")) then
    return self:climbs_out({ item = "rope_30", difficulty = 12 })
  elseif
    self:has_trait(trait_web_rappel) and gapi.query_yn(locale.gettext("You step into a sinkhole!  Throw a web out to try to catch something?"))
  then
    return self:climbs_out({ item = "rope_30", difficulty = 3 })
  end
  return false
end

---@param params TrapParams
function actions.sinkhole(params)
  local who, pos = params.target, params.pos
  if not who or who:is_tiny() then return false end
  local person = who:as_character()
  if person then
    local escaped = person:escapes_sinkhole()
    who:add_msg({
      type = MsgType.warning,
      player = locale.gettext("The sinkhole collapses!"),
      npc = locale.gettext("A sinkhole under <npcname> collapses!"),
    })
    -- The sinkhole stays, because nobody fell into it.
    if escaped then return true end
    who:add_msg({
      type = MsgType.bad,
      player = locale.gettext("You fall into the sinkhole!"),
      npc = locale.gettext("<npcname> falls into a sinkhole!"),
    })
  elseif who:has_effect(effect_ridden) then
    who:tell_rider({ type = MsgType.bad, text = locale.gettext("Your %s falls into a sinkhole!") })
    gapi.get_avatar():forced_dismount()
  end
  went_off(pos)
  dig_pit(pos)
  who:mod_moves(-100)
  actions.pit(params)
  return true
end

---@param pos TripointBubMs
---@param visit fun(map: Map, tile: TripointBubMs)
local for_each_tile = function(pos, visit)
  local map = gapi.get_map()
  local last = map:get_map_size() - 1
  for x = 0, last do
    for y = 0, last do
      visit(map, TripointBubMs.new(x, y, pos.z))
    end
  end
end

---@param params TrapParams
function actions.temple_flood(params)
  local who = params.target
  if not who or not who:is_avatar() then return false end
  gapi.add_msg(MsgType.warning, locale.gettext("You step on a loose tile, and water starts to flood the room!"))
  local flood = TrapId.new("tr_temple_flood"):int_id()
  for_each_tile(params.pos, function(map, tile)
    if map:get_trap_at(tile) == flood then map:remove_trap_at(tile) end
  end)
  gapi.add_timed_event({ type = "temple_flood", delay = TimeDuration.from_turns(3) })
  return went_off(params.pos)
end

-- The color of the tile that the avatar steps on names the color of the tiles that change.
local toggled_color = { t_floor_red = "green", t_floor_green = "blue", t_floor_blue = "red" }

---@param params TrapParams
function actions.temple_toggle(params)
  local who = params.target
  if not who or not who:is_avatar() then return false end
  gapi.add_msg(locale.gettext("You hear the grinding of shifting rock."))
  local color = toggled_color[gapi.get_map():ter_id_at(params.pos)]
  if color then
    local rock = TerId.new("t_rock_" .. color):int_id()
    local floor = TerId.new("t_floor_" .. color):int_id()
    for_each_tile(params.pos, function(map, tile)
      local terrain = map:get_ter_at(tile)
      if terrain == rock then
        map:set_ter_at(tile, floor)
      elseif terrain == floor then
        map:set_ter_at(tile, rock)
      end
    end)
  end
  return went_off(params.pos)
end

---@param pos TripointBubMs
---@param who Character
local flashes = function(pos, who)
  if one_in(3) then
    who:add_msg({ type = MsgType.bad, player = locale.gettext("You're bathed in radiation!") })
    who:irradiate(gapi.rng(10, 30), false)
  elseif one_in(4) then
    who:add_msg({ type = MsgType.bad, player = locale.gettext("A blinding flash strikes you!") })
    gapi.flashbang(pos)
  else
    who:add_msg({ type = MsgType.neutral, player = locale.gettext("Small flashes surround you.") })
  end
end

---@param params TrapParams
function actions.glow(params)
  local who = params.target
  if not who then return false end
  local person = who:as_character()
  if person then
    flashes(params.pos, person)
  else
    if one_in(3) then
      who:damage_part({ part = "torso", damage = damage_of({ type = DamageType.DT_ACID, amount = gapi.rng(5, 10) }) })
      who:set_speed_base(trunc(who:get_speed_base() * 0.9))
    end
    if who:has_effect(effect_ridden) then flashes(params.pos, gapi.get_avatar()) end
  end
  who:check_dead_state()
  return went_off(params.pos)
end

---@param params TrapParams
function actions.hum(params)
  local volume = gapi.rng(35, 120)
  --~ a very loud humming sound
  local text = locale.gettext("VRMMMMMM")
  if volume <= 40 then
    --~ a quiet humming sound
    text = locale.gettext("hrm")
  elseif volume <= 70 then
    --~ a humming sound
    text = locale.gettext("hrmmm")
  elseif volume <= 90 then
    --~ a loud humming sound
    text = locale.gettext("HRMMM")
  end
  gapi.sound({ pos = params.pos, volume = string.format("%d dB", volume), category = "activity", text = text, id = "humming", variant = "machinery" })
  return went_off(params.pos)
end

---Lets a monster appear five tiles away, in sight of the trap, and removes the trap then.
---@param opts { pos: TripointBubMs, monster: string, text: string }
local summon = function(opts)
  local pos = opts.pos
  local map = gapi.get_map()
  for _ = 1, 10 do
    local across = one_in(2)
    local along, away
    if across then
      along = gapi.rng(-5, 5)
      away = one_in(2) and -5 or 5
    else
      away = one_in(2) and -5 or 5
      along = gapi.rng(-5, 5)
    end
    local place = pos + TripointRelMs.new(across and along or away, across and away or along, 0)
    local spawned = map:sees(place, pos) and gapi.place_critter_at(MonsterTypeId.new(opts.monster), place)
    if spawned then
      if gapi.get_avatar():sees(spawned) then gapi.add_msg(MsgType.warning, opts.text) end
      map:remove_trap_at(pos)
      return
    end
  end
end

---@param params TrapParams
function actions.shadow(params)
  local who = params.target
  if not who or not who:is_avatar() then return false end
  summon({ pos = params.pos, monster = "mon_shadow", text = locale.gettext("A shadow forms nearby.") })
  return went_off(params.pos)
end

---@param params TrapParams
function actions.snake(params)
  local pos = params.pos
  --~ the sound a snake makes
  gapi.sound({
    pos = pos,
    volume = "40 dB",
    category = "movement",
    text = locale.gettext("ssssssss"),
    id = "misc",
    variant = "snake_hiss",
  })
  if one_in(6) then gapi.get_map():remove_trap_at(pos) end
  if one_in(3) then summon({ pos = pos, monster = "mon_shadow_snake", text = locale.gettext("A shadowy snake forms nearby.") }) end
  return went_off(pos)
end

---@param params TrapParams
function actions.drain(params)
  local who = params.target
  if not who then return false end
  who:add_msg({ type = MsgType.bad, player = locale.gettext("You feel your life force sapping away.") })
  local person = who:as_character()
  if person then
    person:hurtall(1, nil, true)
  else
    who:damage_part({ part = "torso", damage = damage_of({ type = DamageType.DT_TRUE, amount = 1 }) })
  end
  who:check_dead_state()
  return went_off(params.pos)
end

---Clear a landing for the avatar when a monster blocks the first step down.
---@param who Creature
---@param below TripointBubMs
local function clear_landing(who, below)
  local other = gapi.get_creature_at(below, true)
  if not other or not other:is_monster() then return false end
  local free = {}
  local tiles = gapi.get_map():points_in_radius(below, 1)
  for _, tile in ipairs(tiles) do
    if gapi.is_empty(tile) then free[#free + 1] = TripointBubMs.new(tile.x, tile.y, tile.z) end
  end
  if #free == 0 then
    other:set_pos_ms(who:get_pos_ms())
    gapi.add_msg(MsgType.bad, string.format(locale.gettext("You fall down under %s!"), other:disp_name(false, false)))
  else
    other:set_pos_ms(free[gapi.rng(1, #free)])
  end
  return true
end

---@param params TrapParams
function actions.ledge(params)
  local who = params.target
  if not who then return false end
  local monster = who:as_monster()
  if monster and monster:flies() then return false end
  local map, down = gapi.get_map(), TripointRelMs.new(0, 0, -1)
  local where, height = params.pos, 0
  while map:can_fly_between(where, where + down) and not gapi.get_creature_at(where + down) do
    where, height = where + down, height + 1
  end
  if height == 0 then
    if not who:is_avatar() or not clear_landing(who, where + down) then return false end
    where, height = where + down, 1
  end
  who:add_msg_if_npc(locale.gettext("<npcname> falls down a level!"))
  local person = who:as_character()
  if not person then
    -- Move the rider first so a falling mount does not dismount them in midair.
    if who:is_avatar_mount() then gapi.get_avatar():set_pos_ms(where) end
    who:set_pos_ms(where)
    who:impact({ force = height * 10, pos = where })
  else
    if person:is_avatar() then
      if person:can_fly() then return false end
      local text = locale.vgettext("You fall down %d story!", "You fall down %d stories!", height)
      gapi.add_msg(MsgType.bad, string.format(text, height))
      gapi.change_level(-height)
    else
      person:set_pos_ms(where)
    end
    if not person:lands_softly(true) then person:impact({ force = height * 30, pos = where }) end
  end
  return went_off(params.pos)
end

---@param params TrapParams
function actions.spell(params)
  local who = params.target
  if not who then return false end
  who:add_msg({
    type = MsgType.bad,
    player = string.format(locale.gettext("You trigger a %s!"), params.name),
    npc = string.format(locale.gettext("<npcname> triggers a %s!"), params.name),
  })
  local trap = gapi.get_map():get_trap_at(params.pos):obj()
  return trap:cast_at({ target = who, pos = params.pos }) and went_off(params.pos)
end

---@param params TrapParams
function actions.map_regen(params)
  local person = params.target and params.target:as_character()
  if not person then return false end
  person:add_msg({ type = MsgType.warning, player = locale.gettext("Your surroundings shift!") })
  local map = gapi.get_map()
  local trap = map:get_trap_at(params.pos):obj()
  map:remove_trap_at(params.pos)
  -- The update can place another trap here. Leave it alone.
  if trap:regenerate({ user = person, pos = params.pos }) then return true end
  gapi.popup(locale.gettext("Failed to generate the new map"))
  return false
end

return actions
