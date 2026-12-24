-- What monsters do in several of their special attacks, as methods.

require("lua/lib/methods")
local common = require("lua/monster_attacks/common")
local fill = common.fill

---How many tiles away the other creature is.
---@param other Creature
---@return integer
function Creature:tiles_to(other) return common.tile_distance(self:get_pos_ms(), other:get_pos_ms()) end

---Whether the avatar sees the creature.
---@return boolean
function Creature:is_seen() return gapi.get_avatar():sees(self) end

---Tells the player what the monster does, if the avatar sees it.
---@param opts { text: string, type: MsgType? } the text has a place for the name of the monster
function Monster:show(opts)
  if self:is_seen() then gapi.add_msg(opts.type or MsgType.neutral, fill(opts.text, self:name(1))) end
end

---Whether the monster sees the target within the range.
---@param opts { target: Creature?, range: integer }
---@return boolean
function Monster:has_in_reach(opts)
  local target = opts.target
  return target ~= nil and self:tiles_to(target) <= opts.range and self:sees(target)
end

---Whether the target is next to the monster, in reach even through an open floor, and seen.
---@param target Creature?
---@return boolean
function Monster:can_strike(target) return target ~= nil and self:is_adjacent(target, true) and self:sees(target) end

---@class MonsterSound
---@field volume string such as `"60 dB"`
---@field category string
---@field text string
---@field id string? of the audio clip
---@field variant string? of the audio clip

---Makes a sound that comes from the monster.
---@param opts MonsterSound
function Monster:make_sound(opts)
  gapi.sound({
    pos = self:get_pos_ms(),
    volume = opts.volume,
    category = opts.category,
    text = opts.text,
    id = opts.id,
    variant = opts.variant,
    source = self,
  })
end

---@class DodgeTexts
---@field target Creature
---@field player string shown if the avatar dodges
---@field npc string shown if someone else does
---@field type MsgType?
---@field reflex boolean? whether to show the text for a dodge by reflex too

---Whether the target gets out of the way of a blow, by reflex or by skill.
---@param opts DodgeTexts
---@return boolean
function Monster:is_evaded(opts)
  local target = opts.target
  local reflex = target:uncanny_dodge()
  if not reflex and not self:dodge_check(target) then return false end
  if opts.reflex or not reflex then
    target:add_msg({ player = opts.player, npc = opts.npc, type = opts.type or MsgType.neutral })
  end
  if not reflex then target:on_dodge(self, self:get_type():obj().melee_skill * 2) end
  return true
end

---Like `is_evaded`, with the usual texts.
---@param target Creature
---@return boolean
function Monster:is_dodged_by(target)
  return self:is_evaded({
    target = target,
    player = locale.gettext("You dodge it!"),
    npc = locale.gettext("<npcname> dodges it!"),
  })
end

---The first type for the avatar, the second for others.
---@param opts { avatar: MsgType, other: MsgType }
---@return MsgType
function Creature:choose_msg_type(opts) return self:is_avatar() and opts.avatar or opts.other end

---Follows the line from the monster to the target. Returns the first tile where a solid thing stops it.
---@param opts { target: Creature, visit: fun(pos: TripointBubMs)? } `visit` gets each tile, the blocked one too
---@return TripointBubMs?
function Monster:find_obstacle_to(opts)
  local map = gapi.get_map()
  local last = self:get_pos_ms()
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
---@return Item?
function Character:get_weapon() return self:wielded_items()[1] end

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
---@param opts Strike
---@return integer
function Monster:strike_part(opts)
  local target, part = opts.target, opts.part
  local damage = target:hurt_part({ source = self, part = part, type = opts.type, amount = opts.amount })
  local hurts = damage > 0
  local texts = hurts and opts.hurt or opts.blocked
  local part_name = hurts and opts.subject and gapi.body_part_name(part) or gapi.body_part_name_accusative(part)
  target:add_msg({
    player = fill(texts.player, self:name(1), part_name, damage),
    npc = fill(texts.npc, self:name(1), part_name, damage),
    type = hurts and target:choose_msg_type({ avatar = MsgType.bad, other = opts.npc_type }) or MsgType.neutral,
  })
  return damage
end

---The empty tiles next to the monster.
---@return TripointBubMs[]
function Monster:find_free_tiles()
  local free = {}
  for _, p in ipairs(gapi.get_map():points_in_radius(self:get_pos_ms(), 1)) do
    if gapi.is_empty(p) then table.insert(free, p) end
  end
  return free
end

---Grows a monster on a tile, as an ally of the one that attacks. Returns nil if there is no room.
---@param opts { id: MonsterTypeId, pos: TripointBubMs }
---@return Monster?
function Monster:raise_ally(opts)
  local ally = gapi.place_critter_at(opts.id, opts.pos)
  if ally then ally:make_ally(self) end
  return ally
end
