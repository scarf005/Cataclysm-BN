-- What the item uses in this folder share.

local helpers = {}

---Shows a message only if the user is the avatar.
---@param user Character
---@param message { text: string, kind: MsgType? } The kind is neutral if left out.
helpers.tell = function(user, message)
  if user:is_avatar() then gapi.add_msg(message.kind or MsgType.neutral, message.text) end
end

---@param item Item
---@return integer
helpers.charges_to_use = function(item) return item:get_type():obj():charges_to_use() end

---@param item Item
---@return string
helpers.name_of = function(item) return item:tname(1, true, 0) end

---True once in `n` times on average, and always if `n` is 1 or less.
---@param n integer
---@return boolean
helpers.one_in = function(n) return n <= 1 or gapi.rng(0, n - 1) == 0 end

---Makes the character hungrier, in the units that the item uses count in: 288 are a day of food.
---@param user Character
---@param hunger integer
helpers.mod_hunger = function(user, hunger) user:mod_stored_kcal(-math.floor(hunger * 2500 / 288 + 0.5)) end

---Leaves the empty syringe of a dose, as old as the dose.
---@param user Character
---@param item Item
helpers.keep_syringe = function(user, item)
  local syringe = gapi.create_item(ItypeId.new("syringe"), -1)
  syringe:set_age(item:age())
  user:add_item(syringe)
end

return helpers
