-- What activating an artifact does, by the names that its type lists in `effects_activated`.

require("lua/lib/methods")
local helpers = require("lua/iuse/helpers")
local one_in = helpers.one_in

local effect_adrenaline = EffectTypeId.new("adrenaline")
local effect_attention = EffectTypeId.new("attention")
local effect_pet = EffectTypeId.new("pet")
local effect_stunned = EffectTypeId.new("stunned")
local effect_teleglow = EffectTypeId.new("teleglow")
local fd_acid = FieldTypeId.new("fd_acid")
local fd_blood = FieldTypeId.new("fd_blood")
local fd_electricity = FieldTypeId.new("fd_electricity")
local fd_fatigue = FieldTypeId.new("fd_fatigue")
local fd_fire = FieldTypeId.new("fd_fire")
local fd_nuke_gas = FieldTypeId.new("fd_nuke_gas")
local mon_bee = MonsterTypeId.new("mon_bee")
local mon_fly = MonsterTypeId.new("mon_fly")
local mon_shadow = MonsterTypeId.new("mon_shadow")
local mon_wasp = MonsterTypeId.new("mon_wasp")
local morale_feeling_good = MoraleTypeDataId.new("morale_feeling_good")
local morale_scream = MoraleTypeDataId.new("morale_scream")
local torso = BodyPartTypeId.new("torso")

-- How far an artifact reaches to stun or charm monsters.
local reach = 8
local no_age = TimeDuration.from_turns(0)

---@param low TimeDuration
---@param high TimeDuration
---@return TimeDuration
local between = function(low, high) return low:make_random(high) end

---Calls `visit` for each monster near a character, hallucinations included.
---@param visit fun(monster: Monster)
function Character:for_each_monster_near(visit)
  local center = self:get_pos_ms()
  -- The filter takes a circle, so this asks for the one around the square and leaves out the rest.
  local near = gapi.get_monsters_if({ within_range_of = { range = reach * math.sqrt(2), monsters = { self } } })
  for _, monster in ipairs(near) do
    local pos = monster:get_pos_ms()
    local distance = pos.z == center.z and pos:square_dist(center)
    if distance and distance <= reach then visit(monster) end
  end
end

---Lets lightning run from the user in one of eight directions, with bends.
function Character:cast_lightning()
  local dx, dy = 0, 0
  while dx == 0 and dy == 0 do
    dx, dy = gapi.rng(-1, 1), gapi.rng(-1, 1)
  end
  ---@param step integer
  ---@return integer
  local bend = function(step)
    if not one_in(4) then return step end
    return step == 0 and gapi.rng(0, 1) * 2 - 1 or 0
  end
  local map, pos, field = gapi.get_map(), self:get_pos_ms(), fd_electricity:int_id()
  for _ = 1, gapi.rng(4, 12) do
    pos = pos + PointRelMs.new(dx, dy)
    map:add_field_at(pos, field, gapi.rng(2, 3), no_age)
    dx, dy = bend(dx), bend(dy)
  end
end

---A tile on the edge of the square 5 tiles around a character.
---@return TripointBubMs
function Character:find_edge_tile()
  local along, side = gapi.rng(-5, 5), one_in(2) and -5 or 5
  return self:get_pos_ms() + (one_in(2) and PointRelMs.new(along, side) or PointRelMs.new(side, along))
end

---@return boolean
function Character:summon_shadow()
  for _ = 1, 10 do
    local pos = self:find_edge_tile()
    local shadow = gapi.get_map():sees(pos, self:get_pos_ms()) and gapi.place_critter_at(mon_shadow, pos)
    if shadow then
      shadow:randomize_special("DISAPPEAR")
      return true
    end
  end
  return false
end

---@class ArtifactUse
---@field user Character
---@field item Item

---@type table<string, fun(params: ArtifactUse)>
local effects = {
  AEA_STORM = function(params)
    gapi.sound({
      pos = params.user:get_pos_ms(),
      volume = "160 dB",
      category = "combat",
      text = locale.gettext("Ka-BOOM!"),
      id = "environment",
      variant = "thunder_near",
    })
    for _ = 1, gapi.rng(2, 4) do
      params.user:cast_lightning()
    end
  end,
  AEA_FIREBALL = function(params)
    local pos = gapi.look_around()
    if pos then gapi.explosion({ pos = pos, damage = 24, radius = 0.919, fire = true, source = params.user }) end
  end,
  AEA_ADRENALINE = function(params)
    params.user:tell({ kind = MsgType.good, text = locale.gettext("You're filled with a roaring energy!") })
    params.user:add_effect(effect_adrenaline, between(TimeDuration.from_minutes(2), TimeDuration.from_minutes(3)))
  end,
  AEA_MAP = function(params)
    local user = params.user
    if overmapbuffer.reveal(user:global_square_location():to_omt(), 20) then
      user:tell({ kind = MsgType.warning, text = locale.gettext("You have a vision of the surrounding area…") })
      user:mod_moves(-100)
    end
  end,
  AEA_BLOOD = function(params)
    local map, field = gapi.get_map(), fd_blood:int_id()
    local seen = false
    for _, tile in ipairs(map:points_in_radius(params.user:get_pos_ms(), 4)) do
      if not one_in(4) and map:add_field_at(tile, field, 3, no_age) then
        seen = seen or gapi.get_avatar():sees(tile)
      end
    end
    if seen then params.user:tell({ kind = MsgType.warning, text = locale.gettext("Blood soaks out of the ground and walls.") }) end
  end,
  AEA_FATIGUE = function(params)
    params.user:tell({ kind = MsgType.warning, text = locale.gettext("The fabric of space seems to decay.") })
    local pos = params.user:get_pos_ms() + PointRelMs.new(gapi.rng(-3, 3), gapi.rng(-3, 3))
    gapi.get_map():add_field_at(pos, fd_fatigue:int_id(), gapi.rng(1, 2), no_age)
  end,
  AEA_ACIDBALL = function()
    local pos = gapi.look_around()
    if not pos then return end
    local map = gapi.get_map()
    for _, tile in ipairs(map:points_in_radius(pos, 1)) do
      map:add_field_at(tile, fd_acid:int_id(), gapi.rng(2, 3), no_age)
    end
  end,
  AEA_PULSE = function(params)
    local map, pos = gapi.get_map(), params.user:get_pos_ms()
    gapi.sound({
      pos = pos,
      volume = "80 dB",
      category = "combat",
      text = locale.gettext("The earth shakes!"),
      id = "misc",
      variant = "earthquake",
    })
    for _, tile in ipairs(map:points_in_radius(pos, 2)) do
      -- Several times, so that doors fall too.
      for _ = 1, 3 do
        map:batter(tile, 40, 1)
      end
      if map:is_bashable(tile) and gapi.rng(1, 10) >= 3 then map:batter(tile, 999, 1) end
    end
  end,
  AEA_HEAL = function(params)
    params.user:tell({ kind = MsgType.good, text = locale.gettext("You feel healed.") })
    params.user:healall(2)
  end,
  AEA_CONFUSED = function(params)
    params.user:for_each_monster_near(function(monster) monster:add_effect(effect_stunned, TimeDuration.from_turns(gapi.rng(5, 15))) end)
  end,
  AEA_ENTRANCE = function(params)
    params.user:for_each_monster_near(function(monster)
      if monster.friendly == 0 and gapi.rng(0, 600) > monster:get_hp() then monster:make_friendly() end
    end)
  end,
  AEA_BUGS = function(params)
    local user = params.user
    local roll = gapi.rng(1, 10)
    if roll <= 4 then
      user:tell({ kind = MsgType.warning, text = locale.gettext("Flies buzz around you.") })
      return
    end
    local kind, count = mon_wasp, gapi.rng(1, 2)
    if roll <= 7 then
      user:tell({ kind = MsgType.warning, text = locale.gettext("Giant flies appear!") })
      kind, count = mon_fly, gapi.rng(2, 4)
    elseif roll <= 9 then
      user:tell({ kind = MsgType.warning, text = locale.gettext("Giant bees appear!") })
      kind, count = mon_bee, gapi.rng(1, 3)
    else
      user:tell({ kind = MsgType.warning, text = locale.gettext("Giant wasps appear!") })
    end
    for _ = 1, count do
      local bug = gapi.place_critter_around(kind, user:get_pos_ms(), 1)
      if bug then
        bug.friendly = -1
        bug:add_effect(effect_pet, TimeDuration.from_turns(1))
      end
    end
  end,
  AEA_TELEPORT = function(params) params.user:teleport() end,
  AEA_LIGHT = function(params)
    params.user:tell({ text = string.format(locale.gettext("The %s glows brightly!"), params.item:full_name()) })
    gapi.add_timed_event({ type = "artifact_light", delay = TimeDuration.from_minutes(3) })
  end,
  AEA_GROWTH = function(params) gapi.run_monster_attack("GROWPLANTS", params.user:get_pos_ms()) end,
  AEA_HURTALL = function()
    -- This one really hurts every monster, so no filter applies.
    for _, monster in ipairs(gapi.get_all_monsters()) do
      monster:apply_damage(nil, torso:int_id(), gapi.rng(0, 5), false)
    end
  end,
  AEA_RADIATION = function(params)
    gapi.add_msg(MsgType.warning, locale.gettext("Horrible gases are emitted!"))
    local map = gapi.get_map()
    for _, tile in ipairs(map:points_in_radius(params.user:get_pos_ms(), 1)) do
      map:add_field_at(tile, fd_nuke_gas:int_id(), gapi.rng(2, 3), no_age)
    end
  end,
  AEA_PAIN = function(params)
    params.user:tell({ kind = MsgType.bad, text = locale.gettext("You're wracked with pain!") })
    -- Even those who feel no pain feel this.
    params.user:mod_pain_noresist(gapi.rng(5, 15))
  end,
  AEA_MUTATE = function(params)
    if not one_in(3) then params.user:mutate() end
  end,
  AEA_PARALYZE = function(params)
    params.user:tell({ kind = MsgType.bad, text = locale.gettext("You're paralyzed!") })
    params.user:mod_moves(-gapi.rng(50, 200))
  end,
  AEA_FIRESTORM = function(params)
    params.user:tell({ kind = MsgType.bad, text = locale.gettext("Fire rains down around you!") })
    local map = gapi.get_map()
    for _, tile in ipairs(map:points_in_radius(params.user:get_pos_ms(), 3)) do
      if not one_in(3) then
        map:add_field_at(tile, fd_fire:int_id(), one_in(4) and 2 or 1, TimeDuration.from_minutes(3))
      end
    end
  end,
  AEA_ATTENTION = function(params)
    params.user:tell({ kind = MsgType.warning, text = locale.gettext("You feel like your action has attracted attention.") })
    params.user:add_effect(effect_attention, between(TimeDuration.from_hours(1), TimeDuration.from_hours(3)))
  end,
  AEA_TELEGLOW = function(params)
    params.user:tell({ kind = MsgType.warning, text = locale.gettext("You feel unhinged.") })
    params.user:add_effect(effect_teleglow, between(TimeDuration.from_minutes(30), TimeDuration.from_minutes(120)))
  end,
  AEA_NOISE = function(params)
    local text = locale.gettext("a deafening boom from %s %s")
    gapi.sound({
      pos = params.user:get_pos_ms(),
      volume = "135 dB",
      category = "combat",
      text = string.format(text, params.user:disp_name(true, false), params.item:full_name()),
      id = "misc",
      variant = "shockwave",
    })
  end,
  AEA_SCREAM = function(params)
    local user = params.user
    local text = locale.gettext("a disturbing scream from %s %s")
    gapi.sound({
      pos = user:get_pos_ms(),
      volume = "100 dB",
      category = "alert",
      text = string.format(text, user:disp_name(true, false), params.item:full_name()),
      id = "shout",
      variant = "scream",
    })
    if not user:is_deaf() then
      user:add_morale(morale_scream, -10, 0, TimeDuration.from_minutes(30), TimeDuration.from_minutes(1), false)
    end
  end,
  AEA_DIM = function(params)
    params.user:tell({ text = locale.gettext("The sky starts to dim.") })
    gapi.add_timed_event({ type = "dim", delay = TimeDuration.from_minutes(5) })
  end,
  AEA_FLASH = function(params)
    params.user:tell({ text = string.format(locale.gettext("The %s flashes brightly!"), params.item:full_name()) })
    gapi.flashbang(params.user:get_pos_ms())
  end,
  AEA_VOMIT = function(params)
    params.user:tell({ kind = MsgType.bad, text = locale.gettext("A wave of nausea passes through you!") })
    params.user:vomit()
  end,
  AEA_SHADOWS = function(params)
    local count = 0
    for _ = 1, gapi.rng(4, 8) do
      if params.user:summon_shadow() then count = count + 1 end
    end
    if count > 1 then
      params.user:tell({ kind = MsgType.warning, text = locale.gettext("Shadows form around you.") })
    elseif count == 1 then
      params.user:tell({ kind = MsgType.warning, text = locale.gettext("A shadow forms nearby.") })
    end
  end,
  AEA_STAMINA_EMPTY = function(params)
    params.user:tell({ kind = MsgType.bad, text = locale.gettext("Your body feels like jelly.") })
    params.user:set_stamina(params.user:get_stamina() // gapi.rng(3, 8))
  end,
  AEA_FUN = function(params)
    params.user:tell({ kind = MsgType.good, text = locale.gettext("You're filled with euphoria!") })
    params.user:add_morale(
      morale_feeling_good,
      gapi.rng(20, 50),
      0,
      TimeDuration.from_minutes(5),
      TimeDuration.from_turns(5),
      false
    )
  end,
  -- It does nothing yet.
  AEA_SPLIT = function() end,
}

---@param params ItemUseParams
local activate = function(params)
  local user, item = params.user, params.item
  if user:is_npc() then return 0 end
  local kind = item:get_type():obj()
  if not item:is_artifact() or not item:is_tool() then
    error(string.format("%s is not an artifact that one can activate", item:get_type():str()))
  end
  gapi.send_event("activates_artifact", { character = user, item_name = item:tname(1, false, 0) })

  -- A copy, because one cannot take entries out of a list of the engine.
  local left = {}
  for _, name in ipairs(kind:slot_artifact():effects_activated_names()) do
    table.insert(left, name)
  end
  local count = gapi.rng(1, #left)
  if count < #left then count = count + gapi.rng(1, #left - count) end
  for _ = 1, math.min(count, #left) do
    local name = table.remove(left, gapi.rng(1, #left))
    local effect = effects[name]
    if not effect then error("unknown artifact effect " .. name) end
    effect({ user = user, item = item })
  end
  return item:charges_per_use()
end

return { ARTIFACT = activate }
