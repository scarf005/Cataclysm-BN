-- What the item uses in this folder share.

require("lua/lib/methods")

local random = require("lua/lib/random")

local helpers = { one_in = random.one_in, dice = random.dice }

---@return integer
function Item:charges_per_use() return self:get_type():obj():charges_to_use() end

---Fills the places of a text, such as `%s`, `%d` or `%1$s`. A translation can reorder numbered ones.
---@param text string
---@param ... string|integer
---@return string
helpers.fill = function(text, ...)
  local values = { ... }
  local next_place = 0
  return (
    text:gsub("%%(%d?)%$?([sd%%])", function(place, kind)
      if kind == "%" then return "%" end
      next_place = next_place + 1
      return tostring(values[math.tointeger(tonumber(place)) or next_place])
    end)
  )
end

---Whether the user rides, which stops most work. Tells the avatar so.
---@return boolean
function Character:is_kept_by_riding()
  if self:is_mounted() then self:tell({ kind = MsgType.info, text = locale.gettext("You cannot do that while mounted.") }) end
  return self:is_mounted()
end

---Whether the user is underwater, which stops most work. Tells the avatar so.
---@return boolean
function Character:is_kept_by_diving()
  if self:is_underwater() then
    self:tell({ kind = MsgType.info, text = locale.gettext("You can't do that while underwater.") })
  end
  return self:is_underwater()
end

---Makes the character hungrier, in the units that the item uses count in: 288 are a day of food.
---@param hunger integer
function Character:mod_hunger_units(hunger) self:mod_stored_kcal(-math.floor(hunger * 2500 / 288 + 0.5)) end

---Leaves the empty syringe of a dose, as old as the dose.
---@param item Item
function Character:keep_syringe(item)
  local syringe = gapi.create_item(ItypeId.new("syringe"), -1)
  syringe:set_age(item:age())
  self:add_item(syringe)
end

return helpers
