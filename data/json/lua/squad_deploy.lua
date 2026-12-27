-- Which square each member of a squad takes when the player sends them to a spot together.
-- The engine offers squares that it has checked, checks the answer again and then moves the squad.

local squad_deploy = {
  radius = 5, -- squares around the requested point
  max_misses = 8, -- abort a search with no reachable square
  retry = TimeDuration.from_turns(5),
}

---@class SquadDeployMember
---@field npc_id integer
---@field costs table<integer, integer> steps to each square that this member can reach, by the index of the square

---@class SquadDeployParams
---@field members SquadDeployMember[] in the order of their ids
---@field slots TripointAbsMs[] free squares, the nearest to the chosen spot first

---Minimize total steps first. On a tie keep the leader in front in a narrow passage.
---A longer walk for the front member keeps the rear member from having to pass them.
---@param members SquadDeployMember[]
---@param assigned integer[]
local shorten_walks = function(members, assigned)
  local changed = true
  while changed do
    changed = false
    for a = 1, #members - 1 do
      for b = a + 1, #members do
        local slot_a, slot_b = assigned[a], assigned[b]
        local costs_a, costs_b = members[a].costs, members[b].costs
        local a_to_b, b_to_a = costs_a[slot_b], costs_b[slot_a]
        local a_now, b_now = costs_a[slot_a], costs_b[slot_b]
        if a_now and b_now and a_to_b and b_to_a and (a_to_b + b_to_a < a_now + b_now
          or (a_to_b + b_to_a == a_now + b_now and math.max(a_to_b, b_to_a) < math.max(a_now, b_now))) then
          assigned[a], assigned[b] = slot_b, slot_a
          changed = true
        end
      end
    end
  end
end

---Gives each member a square of their own, as near to the chosen spot as they can reach.
---@param params SquadDeployParams
---@return integer[]? # the index of a square for each member, or nil if there are too few
squad_deploy.assign = function(params)
  local members = params.members
  ---@type integer[]
  local assigned = {}
  -- Admit one square at a time, from the nearest, if the squad can then fill one more.
  local filled = 0
  for new_slot = 1, #params.slots do
    if filled == #members then break end
    ---@type table<integer, true>
    local tried = {}
    ---@param slot integer
    ---@return boolean
    local function fill(slot)
      for index, member in ipairs(members) do
        if member.costs[slot] and not tried[index] then
          tried[index] = true
          if not assigned[index] or fill(assigned[index]) then
            assigned[index] = slot
            return true
          end
        end
      end
      return false
    end
    if fill(new_slot) then filled = filled + 1 end
  end
  if filled < #members then return nil end
  shorten_walks(members, assigned)
  return assigned
end

return squad_deploy
