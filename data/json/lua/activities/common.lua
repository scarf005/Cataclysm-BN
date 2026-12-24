-- What the activities in this folder share.

local examine = require("lua/examine_common")

---One of these texts at random.
---@param texts string[]
---@return string
local pick = function(texts) return (assert(texts[gapi.rng(1, #texts)])) end

---A random number between two others, which may be in any order.
---@param from number
---@param to number
---@return number
local rng_float = function(from, to) return from + (to - from) * gapi.rng(0, 1000000) / 1000000 end

---The nearest whole number. Halves go away from zero.
---@param x number
---@return integer
local round = function(x)
  local rounded = x < 0 and math.ceil(x - 0.5) or math.floor(x + 0.5)
  return (assert(math.tointeger(rounded)))
end

---The whole part of a number.
---@param x number
---@return integer
local truncate = function(x)
  local whole = x < 0 and math.ceil(x) or math.floor(x)
  return (assert(math.tointeger(whole)))
end

---Fills the places of a text. A translation may number them, such as `%2$s`, to reorder them.
---@param text string
---@return string
local format = function(text, ...)
  if text:find("%%%d%$") then return examine.fill(text, ...) end
  return string.format(text, ...)
end

---The numbers of an activity as a list of its own, to change and then assign to `values`.
---@param activity PlayerActivity
---@return integer[]
local copy_values = function(activity)
  local copy = {}
  for index, value in ipairs(activity.values) do
    copy[index] = value
  end
  return copy
end

---Whether something with `x` chances in `y` happens.
---@param x number
---@param y number
---@return boolean
local x_in_y = function(x, y) return rng_float(0, 1) <= x / y end

---The whole part of a number, and one more with the chance that its fraction gives.
---@param x number
---@return integer
local roll_remainder = function(x)
  local whole = truncate(x)
  return x > whole and x_in_y(x - whole, 1) and whole + 1 or whole
end

return {
  add_choice = examine.add_choice,
  copy_values = copy_values,
  fill = require("lua/lib/text").fill,
  format = format,
  one_in = require("lua/lib/random").one_in,
  pick = pick,
  rng_float = rng_float,
  roll_remainder = roll_remainder,
  round = round,
  truncate = truncate,
  x_in_y = x_in_y,
}
