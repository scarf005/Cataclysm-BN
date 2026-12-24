-- Monster special attacks, keyed by the id that monster JSON names in `special_attacks`.
-- Each returns true when the attack happened, which restarts its cooldown.

---@class MonsterAttackParams
---@field monster Monster

require("lua/monster_attacks/methods")
local common = require("lua/monster_attacks/common")

local effect_ai_controlled = EffectTypeId.new("ai_controlled")
local effect_attention = EffectTypeId.new("attention")
local effect_bite = EffectTypeId.new("bite")
local effect_bleed = EffectTypeId.new("bleed")
local effect_command_buff = EffectTypeId.new("command_buff")
local effect_darkness = EffectTypeId.new("darkness")
local effect_rat = EffectTypeId.new("rat")
local effect_shrieking = EffectTypeId.new("shrieking")
local flag_dimensional_anchor = JsonFlagId.new("DIMENSIONAL_ANCHOR")
local morale_support = MoraleTypeDataId.new("morale_support")
local mon_blob_brain = MonsterTypeId.new("mon_blob_brain")
local mon_breather = MonsterTypeId.new("mon_breather")
local mon_breather_hub = MonsterTypeId.new("mon_breather_hub")
local mon_creeper_vine = MonsterTypeId.new("mon_creeper_vine")
local mon_shadow = MonsterTypeId.new("mon_shadow")
local species_blob = SpeciesTypeId.new("BLOB")

local function say(lines, msg_type) gapi.add_msg(msg_type or MsgType.neutral, lines[gapi.rng(1, #lines)]) end

---The monster spends its moves on a cry that alerts others. Always returns true.
---@param opts { moves: integer, volume: string, text: string, id: string, variant: string }
---@return boolean
function Monster:cry(opts)
  self:mod_moves(-opts.moves)
  self:make_sound({ volume = opts.volume, category = "alert", text = opts.text, id = opts.id, variant = opts.variant })
  return true
end

---Fills the tiles around the monster with fungal haze.
---@param opts { radius: integer }
function Monster:spread_haze(opts)
  local map = gapi.get_map()
  local haze = FieldTypeId.new("fd_fungal_haze"):int_id()
  local age = TimeDuration.from_turns(0)
  for _, p in ipairs(map:points_in_radius(self:get_pos_ms(), opts.radius)) do
    map:add_field_at(p, haze, gapi.rng(1, 2), age)
  end
end

local attacks = {}
---@type table<string, MonsterAttackConditions>
local when = {}

when.SHRIEK = { target_within = 4 }
---@param params MonsterAttackParams
function attacks.SHRIEK(params)
  local monster = params.monster
  return monster:cry({ moves = 240, volume = "120 dB", text = locale.gettext("a terrible shriek!"), id = "shout", variant = "shriek" })
end

when.SHRIEK_ALERT = { can_act = true, without_effect = "shrieking", target_within = 15 }
---@param params MonsterAttackParams
function attacks.SHRIEK_ALERT(params)
  local monster = params.monster
  if monster:is_seen() then gapi.add_msg(string.format(locale.gettext("The %s begins shrieking!"), monster:name(1))) end
  monster:cry({ moves = 150, volume = "120 dB", text = locale.gettext("a piercing wail!"), id = "shout", variant = "wail" })
  monster:add_effect(effect_shrieking, TimeDuration.from_minutes(1))
  return true
end

when.HOWL = { target_within = 4 }
---@param params MonsterAttackParams
function attacks.HOWL(params)
  local monster = params.monster
  monster:cry({ moves = 200, volume = "100 dB", text = locale.gettext("an ear-piercing howl!"), id = "shout", variant = "howl" })
  -- A friendly howler may win over one other of its kind.
  if monster.friendly ~= 0 then
    for _, other in ipairs(gapi.get_monsters_if({ type_ids = { monster:get_type() } })) do
      if gapi.rng(0, 3) == 0 then
        other.friendly = monster.friendly
        break
      end
    end
  end
  return true
end

when.RATTLE = { avatar_within = 4, sees_avatar = true }
---@param params MonsterAttackParams
function attacks.RATTLE(params)
  local monster = params.monster
  -- The snake rattles at the avatar, not at its attack target.
  if monster.friendly ~= 0 and monster:tiles_to(gapi.get_avatar()) > 1 then return false end
  return monster:cry({
    moves = 20,
    volume = "60 dB",
    text = locale.gettext("a sibilant rattling sound!"),
    id = "misc",
    variant = "rattling",
  })
end

---@param params MonsterAttackParams
function attacks.FUNGUS_HAZE(params)
  local monster = params.monster
  --~ That spore sound again
  monster:make_sound({ volume = "60 dB", category = "combat", text = locale.gettext("Pouf!"), id = "misc", variant = "puff" })
  if monster:is_seen() then
    gapi.add_msg(
      MsgType.info,
      string.format(locale.gettext("The %s pulses, and fresh fungal material bursts forth."), monster:name(1))
    )
  end
  monster:mod_moves(-150)
  monster:spread_haze({ radius = 3 })
  return true
end

-- Fungal fire-suppressor: puts out nearby fire, or else spreads haze.
---@param params MonsterAttackParams
function attacks.FUNGUS_BIG_BLOSSOM(params)
  local monster = params.monster
  local map = gapi.get_map()
  local seen = monster:is_seen()
  local fire = FieldTypeId.new("fd_fire"):int_id()
  local smoke = FieldTypeId.new("fd_smoke"):int_id()
  local haze = FieldTypeId.new("fd_fungal_haze"):int_id()
  local firealarm = false
  for _, p in ipairs(map:points_in_radius(monster:get_pos_ms(), 6)) do
    if map:get_field_int_at(p, fire) ~= 0 then firealarm = true end
    if firealarm then
      map:remove_field_at(p, fire)
      map:remove_field_at(p, smoke)
      map:add_field_at(p, haze, 3, TimeDuration.from_turns(0))
    end
  end
  if firealarm then
    if seen then gapi.add_msg(MsgType.warning, string.format(locale.gettext("The %s suddenly inhales!"), monster:name(1))) end
    --~ Sound of a giant fungal blossom inhaling
    monster:make_sound({ volume = "80 dB", category = "combat", text = locale.gettext("WOOOSH!"), id = "misc", variant = "inhale" })
    if seen then
      gapi.add_msg(
        MsgType.bad,
        string.format(locale.gettext("The %s discharges an immense flow of spores, smothering the flames!"), monster:name(1))
      )
    end
    --~ Sound of a giant fungal blossom blowing out the dangerous fire!
    monster:make_sound({ volume = "80 dB", category = "combat", text = locale.gettext("POUFF!"), id = "misc", variant = "exhale" })
    return true
  end
  --~ That spore sound, much louder
  monster:make_sound({ volume = "70 dB", category = "combat", text = locale.gettext("POUF"), id = "misc", variant = "puff" })
  if seen then
    gapi.add_msg(
      MsgType.info,
      string.format(locale.gettext("The %s pulses, and fresh fungal material bursts forth!"), monster:name(1))
    )
  end
  monster:mod_moves(-150)
  monster:spread_haze({ radius = 12 })
  return true
end

when.SLIMESPRING = { avatar_within = 30 }
---@param params MonsterAttackParams
function attacks.SLIMESPRING(params)
  local monster = params.monster
  local you = gapi.get_avatar()
  -- This morale buff effect could get spammy
  if you:get_morale_level() <= 1 then
    --~ Your slimes try to cheer you up!  Lowercase is intended: they're small voices.
    say({
      locale.gettext('"hey, it\'s gonna be all right!"'),
      locale.gettext('"we\'ll get through this!"'),
      locale.gettext('"i\'m here for you!"'),
    }, MsgType.good)
    you:add_morale(morale_support, 10, 50, TimeDuration.from_hours(1), TimeDuration.from_minutes(30), false)
  end
  if monster:tiles_to(you) > 3 or not monster:sees(you) then return true end
  if not (you:has_effect(effect_bleed) or you:has_effect(effect_bite)) then return true end
  --~ Lowercase is intended: they're small voices.
  gapi.add_msg(locale.gettext('"let me help!"'))
  if you:has_effect(effect_bite) then
    if gapi.rng(0, 2) == 0 then
      you:remove_effect(effect_bite)
      gapi.add_msg(MsgType.good, locale.gettext("The slime cleans you out!"))
    else
      gapi.add_msg(locale.gettext("The slime flows over you, but your gouges still ache."))
    end
  end
  if you:has_effect(effect_bleed) then
    if gapi.rng(0, 1) == 0 then
      you:remove_effect(effect_bleed)
      gapi.add_msg(MsgType.good, locale.gettext("The slime seals up your leaks!"))
    else
      gapi.add_msg(locale.gettext("The slime flows over you, but your fluids are still leaking."))
    end
  end
  return true
end

when.DARKMAN = { friendly = false, avatar_within = 40 }
---@param params MonsterAttackParams
function attacks.DARKMAN(params)
  local monster = params.monster
  local you = gapi.get_avatar()
  if not monster:sees(you) then return true end
  local shadow = gapi.place_critter_around(mon_shadow, monster:get_pos_ms(), 1)
  if shadow then
    monster:mod_moves(-10)
    shadow:make_ally(monster)
    if you:sees(monster) then
      gapi.add_msg(MsgType.warning, string.format(locale.gettext("A shadow splits from the %s!"), monster:name(1)))
    end
  end
  say({
    locale.gettext('"Stop it please"'),
    locale.gettext('"Let us help you"'),
    locale.gettext('"We wish you no harm"'),
    locale.gettext('"Do not fear"'),
    locale.gettext('"We can help you"'),
    locale.gettext('"We are friendly"'),
    locale.gettext('"Please dont"'),
  })
  you:add_effect(effect_darkness, TimeDuration.from_turns(1))
  return true
end

-- The brain blob keeps about a third of the blobs around itself and sends the rest after the avatar.
when.CALLBLOBS = { friendly = false }
---@param params MonsterAttackParams
function attacks.CALLBLOBS(params)
  local monster = params.monster
  local enemy = gapi.get_avatar():get_pos_ms()
  local posts = gapi.closest_points_first(monster:get_pos_ms(), 3)
  local blobs = {}
  for _, blob in ipairs(gapi.get_monsters_if({ species_ids = { species_blob } })) do
    if blob:get_type() ~= mon_blob_brain then table.insert(blobs, blob) end
  end
  local guards = math.min(#blobs // 3, #posts)
  for i, blob in ipairs(blobs) do
    local post = enemy
    if i <= guards then post = posts[#posts * (i - 1) // guards + 1] or enemy end
    blob:set_move_target(post)
    if not blob:has_effect(effect_ai_controlled) then
      blob:add_effect(effect_ai_controlled, TimeDuration.from_turns(1))
    end
  end
  return true
end

---@param params MonsterAttackParams
function attacks.DANCE(params)
  local monster = params.monster
  if monster:is_seen() then
    local name = monster:name(1)
    say({
      string.format(locale.gettext("The %s swings its arms from side to side!"), name),
      string.format(locale.gettext("The %s does some fancy footwork!"), name),
      string.format(locale.gettext("The %s shrugs its shoulders!"), name),
      string.format(locale.gettext("The %s spins in place!"), name),
      string.format(locale.gettext("The %s crouches on the ground!"), name),
      string.format(locale.gettext("The %s looks left and right!"), name),
      string.format(locale.gettext("The %s jumps back and forth!"), name),
      string.format(locale.gettext("The %s raises its arms in the air!"), name),
      string.format(locale.gettext("The %s swings its hips!"), name),
      string.format(locale.gettext("The %s claps!"), name),
    })
  end
  return true
end

when.COMMAND_BUFF = { has_target = true }
---@param params MonsterAttackParams
function attacks.COMMAND_BUFF(params)
  local monster = params.monster
  local enemy = monster:attack_target()
  if not enemy then return false end
  local to = enemy:get_pos_ms()
  local half_max = gapi.get_effect_max_duration(effect_command_buff) / 2
  local aggroed = 0
  local allies = gapi.get_monsters_if({ within = { pos = monster:get_pos_ms(), range = 30 }, friendly_to = { monster } })
  for _, ally in ipairs(allies) do
    local left = ally:get_effect_dur(effect_command_buff)
    if left < half_max then ally:add_effect(effect_command_buff, half_max - left) end
    if ally:move_target() ~= to and ally:attitude_to(enemy) == Attitude.Hostile then
      ally:set_move_target(to)
      aggroed = aggroed + 1
    end
  end
  if aggroed > 0 and enemy:is_avatar() then
    if enemy:sees(monster) then
      gapi.add_msg(
        MsgType.warning,
        string.format(locale.gettext("%s points in your direction."), monster:disp_name(false, true))
      )
    end
    if aggroed > 25 then
      gapi.add_msg(MsgType.bad, locale.gettext("You feel intensely hated for a moment."))
    elseif aggroed > 5 then
      gapi.add_msg(MsgType.warning, locale.gettext("You feel an angry presence."))
    end
  end
  return true
end

when.RATKING = { friendly = false, avatar_within = 50 }
---@param params MonsterAttackParams
function attacks.RATKING(params)
  local monster = params.monster
  local you = gapi.get_avatar()
  -- Z-level ratting is disabled or it can get silly.
  if monster:get_pos_ms().z ~= you:get_pos_ms().z then return false end
  say({
    locale.gettext('"YOU… ARE FILTH…"'),
    locale.gettext('"VERMIN… YOU ARE VERMIN…"'),
    locale.gettext('"LEAVE NOW…"'),
    locale.gettext('"WE… WILL FEAST… UPON YOU…"'),
    locale.gettext('"FOUL INTERLOPER…"'),
  }, MsgType.warning)
  if monster:tiles_to(you) <= 10 then you:add_effect(effect_rat, TimeDuration.from_minutes(3)) end
  return true
end

-- Breathers multiply only near a hub.
---@param params MonsterAttackParams
function attacks.BREATHE(params)
  local monster = params.monster
  -- It takes a while
  monster:mod_moves(-100)
  local able = monster:get_type() == mon_breather_hub
  if not able then
    for _, p in ipairs(gapi.get_map():points_in_radius(monster:get_pos_ms(), 3)) do
      local mon = gapi.get_monster_at(p)
      if mon and mon:get_type() == mon_breather_hub then
        able = true
        break
      end
    end
  end
  if not able then return true end
  local spawned = gapi.place_critter_around(mon_breather, monster:get_pos_ms(), 1)
  if spawned then
    spawned:reset_special("BREATHE")
    spawned:make_ally(monster)
  end
  return true
end

when.STARE = { friendly = false }
---@param params MonsterAttackParams
function attacks.STARE(params)
  local monster = params.monster
  local you = gapi.get_avatar()
  monster:mod_moves(-200)
  if not monster:sees(you) then return true end
  -- Dimensional effects don't take against dimensionally anchored foes.
  if
    you:worn_with_flag(flag_dimensional_anchor, BodyPartTypeIntId.new(BodyPartTypeId.NULL_ID()))
    or you:has_effect_with_flag(flag_dimensional_anchor)
  then
    gapi.add_msg(MsgType.warning, locale.gettext("You feel a strange reverberation across your body."))
    return true
  end
  if you:sees(monster) then
    gapi.add_msg(MsgType.bad, string.format(locale.gettext("The %s stares at you, and you shudder."), monster:name(1)))
  else
    gapi.add_msg(MsgType.bad, locale.gettext("You feel like you're being watched, it makes you sick."))
  end
  you:add_effect(effect_attention, TimeDuration.from_minutes(80))
  return true
end

---@param params MonsterAttackParams
function attacks.GROW_VINE(params)
  local monster = params.monster
  -- Friendly vines keep the area around you free, so you can move.
  if monster.friendly ~= 0 and monster:tiles_to(gapi.get_avatar()) <= 3 then return false end
  monster:mod_moves(-100)
  -- Attempt to fill up to 8 surrounding tiles.  The limit is rolled again for each.
  local i = 0
  while i < gapi.rng(1, 8) do
    local vine = gapi.place_critter_around(mon_creeper_vine, monster:get_pos_ms(), 1)
    if vine then
      vine:make_ally(monster)
      -- The goal of a vine is the position of its parent hub.
      vine:set_move_target(monster:get_pos_ms())
    end
    i = i + 1
  end
  return true
end

local entries = common.with_conditions(attacks, when)
for _, group in ipairs({ "growth", "robots", "creatures", "strikes", "shots", "grabs", "spores", "habits", "devices" }) do
  for name, attack in pairs(require("lua/monster_attacks/" .. group)) do
    entries[name] = attack
  end
end

return entries
