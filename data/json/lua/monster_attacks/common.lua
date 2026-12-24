-- What several monster attacks share.

local common = {
  one_in = require("lua/lib/random").one_in,
  dice = require("lua/lib/random").dice,
  fill = require("lua/lib/text").fill,
}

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

---One of the two tiles beside a diagonal step that a vehicle blocks.
---@param from TripointBubMs
---@param to TripointBubMs
---@return TripointBubMs
function common.corner(from, to)
  if common.one_in(2) then return TripointBubMs.new(from.x, to.y, to.z) end
  return TripointBubMs.new(to.x, from.y, to.z)
end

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

return common
