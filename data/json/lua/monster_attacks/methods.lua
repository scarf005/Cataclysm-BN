-- What monsters do in several of their special attacks, as methods of Monster.

local common = require("lua/monster_attacks/common")

---Whether the avatar sees the monster.
---@return boolean
function Monster:is_seen() return common.avatar_sees(self) end

---Tells the player what the monster does, if the avatar sees it.
---@param opts { text: string, type: MsgType? } the text has a place for the name of the monster
function Monster:show(opts)
  if self:is_seen() then gapi.add_msg(opts.type or MsgType.neutral, common.fill(opts.text, self:name(1))) end
end

---Makes a sound that comes from the monster.
---@param opts MonsterSound
function Monster:make_sound(opts) common.sound(self, opts) end

---Whether the target gets out of the way of the monster, by reflex or by skill.
---@param opts DodgeTexts
---@return boolean
function Monster:is_evaded(opts) return common.evades(self, opts) end

---Whether the monster sees the target within the range.
---@param opts { target: Creature?, range: integer }
---@return boolean
function Monster:has_in_reach(opts) return common.in_reach(self, opts) end

---Puts a monster on a tile, as an ally of this one. Returns nil if there is no room.
---@param opts { id: MonsterTypeId, pos: TripointBubMs }
---@return Monster?
function Monster:raise_ally(opts) return common.grow_ally(self, opts) end
