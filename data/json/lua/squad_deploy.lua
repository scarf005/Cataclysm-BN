-- Which square each member of a squad takes when the player sends them to a spot together.
-- The engine offers squares that it has checked, checks the answer again and then moves the squad.

-- Mods may override radius, max_misses and retry (a TimeDuration). Omitted values use
-- the same defaults as the native server.
local squad_deploy = {}

---@class SquadDeployMember
---@field npc_id integer
---@field costs table<integer, integer> steps to each square that this member can reach, by the index of the square

---@class SquadDeployParams
---@field members SquadDeployMember[] in the order of their ids
---@field slots TripointAbsMs[] free squares, the nearest to the chosen spot first
---@field assigned integer[]? checked server choice of one slot per member, nil when impossible

---Mods can override this function to change only the assignment. The engine checks each slot.
---@param params SquadDeployParams
---@return integer[]?
squad_deploy.assign = function(params)
  return params.assigned
end

return squad_deploy
