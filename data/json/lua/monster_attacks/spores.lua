-- Special attacks that spread fungus.

require("lua/monster_attacks/methods")
local common = require("lua/monster_attacks/common")
local one_in = common.one_in

local mon_fungaloid_young = MonsterTypeId.new("mon_fungaloid_young")

local attacks = {}

---Blows spores into the air around the monster.
---@param opts { radius: integer, spore_chance: number }
function Monster:puff(opts)
  -- It takes a while
  self:mod_moves(-200)
  self:make_sound({
    volume = "60 dB",
    category = "combat",
    --~ the sound of a fungus releasing spores
    text = locale.gettext("Pouf!"),
    id = "misc",
    variant = "puff",
  })
  self:show({ text = locale.gettext("Spores are released from the %s!"), type = MsgType.warning })
  gapi.get_map():fungalize({
    pos = self:get_pos_ms(),
    radius = opts.radius,
    source = self,
    spore_chance = opts.spore_chance,
    airborne = true,
  })
end

---@param params MonsterAttackParams
function attacks.FUNGUS(params)
  local monster = params.monster
  local on_fungus = gapi.get_map():has_ter_flag_at("FUNGUS", monster:get_pos_ms())
  local radius = one_in(4) and 2 or 1
  monster:puff({ radius = radius, spore_chance = (on_fungus and 0.5 or 0.2) / (radius + 1) ^ 2 })
  return true
end

-- Used by Crazy Cataclysm; spawns SpOreos(tm).
attacks.FUNGUS_CORPORATE = attacks.FUNGUS

-- For mods: the more creatures are around, the fewer spores appear.
---@param params MonsterAttackParams
function attacks.FUNGUS_ADVANCED(params)
  local spore_chance = gapi.get_option_float("FUNGUS_SPORE_CHANCE")
  local threshold = gapi.get_option_int("FUNGUS_ADVANCED_CREATURES_THRESHOLD")
  local creatures = gapi.count_creatures()
  -- With a chance of 0.25 and a threshold of 25, a puff makes 2 spores on average up to 25 creatures, 0.5 for 50,
  -- 0.22 for 75 and 0.125 for 100.  If all of them were fungaloids, a generation would make 50, 25, 17 and 13 spores.
  if creatures > threshold then spore_chance = spore_chance * (threshold / creatures) ^ 2 end
  local radius = 1
  if one_in(4) then
    -- The spores of 24 tiles spread over 48.
    radius = 3
    spore_chance = spore_chance * 24 / 48
  end
  params.monster:puff({ radius = radius, spore_chance = spore_chance })
  return true
end

---@param params MonsterAttackParams
function attacks.FUNGAL_TRAIL(params)
  gapi.get_map():spread_fungus(params.monster:get_pos_ms())
  return false
end

---Whether a spore on fungal ground grows up. The more creatures are around, the rarer.
---@param pos TripointBubMs
---@return boolean
local function takes_seed(pos)
  if not gapi.get_option_bool("MON_FUNGALOID_YOUNG_ALLOWED") then return false end
  if not gapi.get_map():has_ter_flag_at("FUNGUS", pos) then return false end
  local base_chance = gapi.get_option_int("MON_FUNGALOID_YOUNG_SPAWN_BASE_RATE")
  local divider = gapi.get_option_int("MON_FUNGALOID_YOUNG_SPAWN_BUBBLE_CREATURES_DIVIDER")
  return one_in(base_chance + gapi.count_creatures() // divider)
end

---@param params MonsterAttackParams
function attacks.PLANT(params)
  local monster = params.monster
  local pos = monster:get_pos_ms()
  if takes_seed(pos) then
    gapi.add_msg(common.fill(locale.gettext("The %s takes seed and becomes a young fungaloid!"), monster:name(1)))
    monster:poly(mon_fungaloid_young)
    -- It takes a while
    monster:mod_moves(-1000)
    return false
  end
  -- Spore blows up and infest some terrain
  monster:show({ text = locale.gettext("The %s suddenly splits and bursts!") })
  monster:set_hp(0)
  local map = gapi.get_map()
  map:spread_fungus(pos)
  map:fungalize({ pos = pos, radius = 1, source = monster, skip_one_in = 3 })
  return true
end

return attacks
