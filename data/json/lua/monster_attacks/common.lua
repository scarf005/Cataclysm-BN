-- What several monster attacks share.

local common = {}

---Whether a chance of one in `chance` comes up.
---@param chance integer
---@return boolean
function common.one_in(chance) return chance <= 1 or gapi.rng(0, chance - 1) == 0 end

---@param number integer
---@param sides integer
---@return integer
function common.dice(number, sides)
  local sum = 0
  for _ = 1, number do
    sum = sum + gapi.rng(1, sides)
  end
  return sum
end

---Puts values into a text. The text may number its places, as in `%1$s`, so that a translation can reorder them.
---@param text string
---@param ... string|integer
---@return string
function common.fill(text, ...)
  if not text:find("%%%d%$") then return string.format(text, ...) end
  local values = { ... }
  return (text:gsub("%%(%d)%$[sd]", function(index) return tostring(values[tonumber(index) or 0]) end))
end

---Drops the fraction of a number.
---@param x number
---@return integer
function common.whole(x)
  if x < 0 then return -(-x // 1 | 0) end
  return x // 1 | 0
end

---@param from TripointBubMs
---@param to TripointBubMs
---@return integer
function common.tile_distance(from, to) return from:rl_dist(to) or error("these places cannot be compared") end

---@param a Creature
---@param b Creature
---@return integer
function common.distance(a, b) return common.tile_distance(a:get_pos_ms(), b:get_pos_ms()) end

---@param z Monster
---@return boolean
function common.avatar_sees(z) return gapi.get_avatar():sees(z) end

---Whether the monster sees the target within the range.
---@param z Monster
---@param opts { target: Creature?, range: integer }
---@return boolean
function common.in_reach(z, opts)
  local target = opts.target
  return target ~= nil and common.distance(z, target) <= opts.range and z:sees(target)
end

---Whether the target is next to the monster, in reach even through an open floor, and seen.
---@param z Monster
---@param target Creature?
---@return boolean
function common.can_strike(z, target) return target ~= nil and z:is_adjacent(target, true) and z:sees(target) end

---@class MonsterSound
---@field volume string such as `"60 dB"`
---@field category string
---@field text string
---@field id string? of the audio clip
---@field variant string? of the audio clip

---Makes a sound that comes from the monster.
---@param z Monster
---@param opts MonsterSound
function common.sound(z, opts)
  gapi.sound({
    pos = z:get_pos_ms(),
    volume = opts.volume,
    category = opts.category,
    text = opts.text,
    id = opts.id,
    variant = opts.variant,
    source = z,
  })
end

---Warns the player of what the monster does, if the avatar sees it.
---@param z Monster
---@param text string with a place for the name of the monster
function common.show(z, text)
  if common.avatar_sees(z) then gapi.add_msg(MsgType.warning, common.fill(text, z:name(1))) end
end

---Whether the target gets out of the way of a blow, by reflex or by skill.
---@param z Monster
---@param target Creature
---@return boolean
function common.dodges(z, target)
  if target:uncanny_dodge() then return true end
  if not z:dodge_check(target) then return false end
  target:add_msg({ player = locale.gettext("You dodge it!"), npc = locale.gettext("<npcname> dodges it!") })
  target:on_dodge(z, z:get_type():obj().melee_skill * 2)
  return true
end

---Hurts one body part and returns the damage that got through the armor.
---@param target Creature
---@param opts { source: Monster, part: BodyPartTypeIntId, type: DamageType, amount: integer }
---@return integer
function common.hurt(target, opts)
  local damage = DamageInstance.new(opts.type, opts.amount, 0, 1, 1)
  return target:deal_damage(opts.source, opts.part, damage):total_damage()
end

---The body part that something growing out of the ground hits.
---@return BodyPartTypeIntId
function common.part_hit_from_below()
  local part = common.one_in(2) and "leg_l" or "leg_r"
  if common.one_in(4) then
    part = "torso"
  elseif common.one_in(2) then
    part = common.one_in(2) and "foot_l" or "foot_r"
  end
  return BodyPartTypeId.new(part):int_id()
end

---The empty tiles next to the monster.
---@param z Monster
---@return TripointBubMs[]
function common.free_tiles(z)
  local free = {}
  for _, p in ipairs(gapi.get_map():points_in_radius(z:get_pos_ms(), 1)) do
    if gapi.is_empty(p) then table.insert(free, p) end
  end
  return free
end

---Grows a monster on a tile, as an ally of the one that attacks. Returns nil if there is no room.
---@param z Monster
---@param opts { id: MonsterTypeId, pos: TripointBubMs }
---@return Monster?
function common.grow_ally(z, opts)
  local ally = gapi.place_critter_at(opts.id, opts.pos)
  if ally then ally:make_ally(z) end
  return ally
end

return common
