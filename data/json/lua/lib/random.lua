-- Chances that scripts share.

local random = {}

---Whether a chance of one in `chance` comes up. It always does for 1 and less.
---@param chance integer
---@return boolean
function random.one_in(chance) return chance <= 1 or gapi.rng(0, chance - 1) == 0 end

return random
