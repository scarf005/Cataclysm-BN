-- What several monster attacks share.

local common = {
  one_in = require("lua/lib/random").one_in,
  fill = require("lua/lib/text").fill,
}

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

---@class DodgeTexts
---@field target Creature
---@field player string shown if the avatar dodges
---@field npc string shown if someone else does
---@field type MsgType?
---@field reflex boolean? whether to show the text for a dodge by reflex too

---Whether the target gets out of the way of a blow, by reflex or by skill.
---@param z Monster
---@param opts DodgeTexts
---@return boolean
function common.evades(z, opts)
  local target = opts.target
  local reflex = target:uncanny_dodge()
  if not reflex and not z:dodge_check(target) then return false end
  if opts.reflex or not reflex then
    target:add_msg({ player = opts.player, npc = opts.npc, type = opts.type or MsgType.neutral })
  end
  if not reflex then target:on_dodge(z, z:get_type():obj().melee_skill * 2) end
  return true
end

---Like `evades`, with the usual texts.
---@param z Monster
---@param target Creature
---@return boolean
function common.dodges(z, target)
  return common.evades(z, {
    target = target,
    player = locale.gettext("You dodge it!"),
    npc = locale.gettext("<npcname> dodges it!"),
  })
end

---The first type for the avatar, the second for others.
---@param target Creature
---@param opts { avatar: MsgType, other: MsgType }
---@return MsgType
function common.msg_type(target, opts) return target:is_avatar() and opts.avatar or opts.other end

---One of the two tiles beside a diagonal step that a vehicle blocks.
---@param from TripointBubMs
---@param to TripointBubMs
---@return TripointBubMs
function common.corner(from, to)
  if common.one_in(2) then return TripointBubMs.new(from.x, to.y, to.z) end
  return TripointBubMs.new(to.x, from.y, to.z)
end

---Follows the line from the monster to the target. Returns the first tile where a solid thing stops it.
---@param z Monster
---@param opts { target: Creature, visit: fun(pos: TripointBubMs)? } `visit` gets each tile, the blocked one too
---@return TripointBubMs?
function common.first_obstacle(z, opts)
  local map = gapi.get_map()
  local last = z:get_pos_ms()
  for _, step in ipairs(map:find_clear_path(last, opts.target:get_pos_ms())) do
    local turned = map:is_obstructed_by_vehicle(last, step)
    local tile = turned and common.corner(last, step) or step
    if opts.visit then opts.visit(tile) end
    if turned or not map:is_passable(tile) then return tile end
    last = tile
  end
  return nil
end

---The weapon in the hand of someone, if there is one.
---@param who Character
---@return Item?
function common.weapon_of(who) return who:wielded_items()[1] end

---Joins each attack with the conditions that the engine checks before it calls the attack.
---@param attacks table<string, fun(params: MonsterAttackParams): boolean>
---@param when table<string, MonsterAttackWhen>
---@return table<string, MonsterAttack>
function common.with_conditions(attacks, when)
  local entries = {}
  for name, attack in pairs(attacks) do
    entries[name] = when[name] and { attack = attack, when = when[name] } or attack
  end
  return entries
end

---Hurts one body part and returns the damage that got through the armor.
---@param target Creature
---@param opts { source: Monster, part: BodyPartTypeIntId, type: DamageType, amount: integer }
---@return integer
function common.hurt(target, opts)
  local damage = DamageInstance.new(opts.type, opts.amount, 0, 1, 1)
  return target:deal_damage(opts.source, opts.part, damage):total_damage()
end

---@class StrikeTexts
---@field player string with places for the monster, the body part and the damage
---@field npc string

---@class Strike
---@field target Creature
---@field part BodyPartTypeIntId
---@field type DamageType
---@field amount integer
---@field hurt StrikeTexts shown if the blow hurts
---@field blocked StrikeTexts shown if the armor stops it
---@field npc_type MsgType of the text about someone else who is hurt
---@field subject boolean? whether the text of `hurt` needs the plain name of the body part, not the accusative

---Hits one body part and says so. Returns the damage that got through the armor.
---@param z Monster
---@param opts Strike
---@return integer
function common.strike(z, opts)
  local target, part = opts.target, opts.part
  local damage = common.hurt(target, { source = z, part = part, type = opts.type, amount = opts.amount })
  local hurts = damage > 0
  local texts = hurts and opts.hurt or opts.blocked
  local part_name = hurts and opts.subject and gapi.body_part_name(part) or gapi.body_part_name_accusative(part)
  target:add_msg({
    player = common.fill(texts.player, z:name(1), part_name, damage),
    npc = common.fill(texts.npc, z:name(1), part_name, damage),
    type = hurts and common.msg_type(target, { avatar = MsgType.bad, other = opts.npc_type }) or MsgType.neutral,
  })
  return damage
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
