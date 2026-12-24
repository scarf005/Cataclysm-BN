-- Uses that change a gun, by the id that items name in `use_action`.

require("lua/lib/methods")
local fill = require("lua/iuse/helpers").fill
local menus = require("lua/iuse/menus")
local options_lib = require("lua/iuse/read_options")

local material_wood = MaterialTypeId.new("wood")
local skill_pistol = SkillId.new("pistol")
local type_barrel = ItypeId.new("barrel_small")
local type_stock = ItypeId.new("stock_small")

local uses = {}

---@param type ItypeId
---@return boolean
function Item:has_gunmod_type(type)
  for _, mod in ipairs(self:get_gunmods()) do
    if mod:get_type() == type then return true end
  end
  return false
end

---Whether a mod sits at a location of the gun, such as "barrel".
---@param location string
---@return boolean
function Item:has_gunmod_at(location)
  for _, mod in ipairs(self:get_gunmods()) do
    if mod:get_type():obj():slot_gunmod():get_location() == location then return true end
  end
  return false
end

---Why the barrel of a gun cannot be sawn off. Empty if it can.
---@return string
function Item:barrel_denial()
  if self:get_type():obj():slot_gun().barrel_volume <= Volume.from_milliliter(0) then
    return locale.gettext("The barrel is too short.")
  end
  if self:has_gunmod_type(type_barrel) then return locale.gettext("The barrel is already sawn-off.") end
  if self:has_gunmod_at("barrel") then return locale.gettext("Can't saw off modified barrels.") end
  return ""
end

---Why the stock of a gun cannot be sawn off. Empty if it can.
---@return string
function Item:stock_denial()
  if self:has_gunmod_type(type_stock) then return locale.gettext("The stock is already sawn-off.") end
  -- Pistols and the like can have a stock mounted onto them.
  if self:has_gunmod_at("stock mount") then return locale.gettext("You can't saw anything off this.") end
  if self:has_gunmod_at("stock") then return locale.gettext("Can't cut off modified stocks.") end
  if self:free_mod_locations("stock") == 0 or self:get_type():obj():slot_gun().skill_used == skill_pistol then
    return locale.gettext("This doesn't have a stock.")
  end
  if not self:is_made_of(material_wood) then return locale.gettext("Can't cut off non-wooden stocks.") end
  return ""
end

---Lets the character choose a gun and take it to hand.
---@param opts { title: string, tool: Item, denial: fun(gun: Item): string }
---@return Item?
function Character:choose_gun_to_saw(opts)
  local guns, denials = {}, {} ---@type Item[], string[]
  for _, item in ipairs(self:items_in_reach(1)) do
    if item:is_gun() then
      table.insert(guns, item)
      table.insert(denials, opts.denial(item))
    end
  end
  local gun = gapi.choose_item({
    user = self,
    title = opts.title,
    hint = fill(locale.gettext("Choose a weapon to use your %s on"), opts.tool:tname(1, false, 0)),
    none = locale.gettext("You don't have any guns."),
    items = guns,
    denials = denials,
    radius = 1,
    weapon_columns = true,
  })
  if gun then return gun:obtain(self) end
  self:tell({ text = locale.gettext("Never mind.") })
end

---@param given table
---@return table
local read_cost = function(given)
  -- Nothing uses the cost, but items may have it.
  return options_lib.with_defaults(given, { cost = 0 })
end

---@type IuseFunctionTable
uses.saw_barrel = {
  read = read_cost,
  use = function(params)
    local user = params.user
    local gun = user:choose_gun_to_saw({
      title = locale.gettext("Saw barrel"),
      tool = params.item,
      denial = Item.barrel_denial,
    })
    if not gun then return 0 end
    user:tell({ text = fill(locale.gettext("You saw down the barrel of your %s."), gun:full_name()) })
    gun:put_in(gapi.create_item(type_barrel, -1))
    return 0
  end,
}

---@type IuseFunctionTable
uses.saw_stock = {
  read = read_cost,
  use = function(params)
    local user = params.user
    local gun = user:choose_gun_to_saw({
      title = locale.gettext("Saw stock"),
      tool = params.item,
      denial = Item.stock_denial,
    })
    if not gun then return 0 end
    user:tell({ text = fill(locale.gettext("You saw down the stock of your %s."), gun:full_name()) })
    gun:put_in(gapi.create_item(type_stock, -1))
    return 0
  end,
}

---The mods of a gun that can be taken off.
---@return Item[]
function Item:removable_gunmods()
  local mods = {} ---@type Item[]
  for _, mod in ipairs(self:get_gunmods()) do
    if not mod:is_irremovable() then table.insert(mods, mod) end
  end
  return mods
end

-- Every gun gets this use when its type loads.
---@type IuseFunctionTable
uses.detach_gunmods = {
  check = function(params)
    if not params.type:slot_gun() then return "it is not a gun" end
  end,
  can_use = function(params)
    local gun = params.item
    if #gun:get_gunmods() == 0 then return false, locale.gettext("Doesn't appear to be modded.") end
    if #gun:removable_gunmods() == 0 then return false, locale.gettext("None of the mods can be removed.") end
    -- A worn gun may hang on the shoulder strap that would come off.
    if params.user:is_worn(gun) then return false, locale.gettext("Has to be taken off first.") end
    return true
  end,
  use = function(params)
    local user, gun = params.user, params.item
    -- Only the player has the menu for it.
    if user:is_npc() then return 0 end
    local mods, names = gun:removable_gunmods(), {}
    for index, mod in ipairs(mods) do
      names[index] = mod:full_name()
    end
    local choice = menus.pick(locale.gettext("Remove which modification?"), names)
    if choice then
      user:remove_gunmod({ gun = gun, mod = assert(mods[choice]) })
    else
      user:tell({ text = locale.gettext("Never mind.") })
    end
    return 0
  end,
}

return uses
