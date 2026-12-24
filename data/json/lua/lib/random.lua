-- Chances that scripts share.

local random = {}

---Whether a chance of one in `chance` comes up. It always does for 1 and less.
---@param chance integer
---@return boolean
function random.one_in(chance) return chance <= 1 or gapi.rng(0, chance - 1) == 0 end

---The sum of `count` dice with this many sides.
---@param opts { count: integer, sides: integer }
---@return integer
function random.dice(opts)
  local sum = 0
  for _ = 1, opts.count do
    sum = sum + gapi.rng(1, opts.sides)
  end
  return sum
end

return random
