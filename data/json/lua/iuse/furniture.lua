-- The use that puts an item up as furniture, by the id that items name in `use_action`.

require("lua/lib/methods")
local helpers = require("lua/iuse/helpers")
local options_lib = require("lua/iuse/read_options")
local fill = helpers.fill

local type_smoker = ItypeId.new("char_smoker")

local uses = {}

---@class DeployFurnitureOptions
---@field furn_type string

---@param type ItypeId
---@return boolean
function FurnRaw:stands_in_for(type)
  for _, tool in ipairs(self:get_pseudo_items()) do
    if tool == type then return true end
  end
  return false
end

---What the furniture is good for, as parts of a sentence.
---@return string[]
function FurnRaw:purposes()
  local purposes = {} ---@type string[]
  for _, purpose in ipairs({
    { self:is_workbench(), locale.gettext("a <info>crafting station</info>") },
    { self:has_flag("BUTCHER_EQ"), locale.gettext("a place to hang <info>corpses for butchering</info>") },
    {
      self:has_flag("FLAT_SURF"),
      locale.gettext("a flat surface to <info>butcher</info> onto or <info>eat meals</info> from"),
    },
    { self:has_flag("CAN_SIT"), locale.gettext("a place to <info>sit</info>") },
    { self:has_flag("HIDE_PLACE"), locale.gettext("a place to <info>hide</info>") },
    { self:has_flag("FIRE_CONTAINER"), locale.gettext("a safe place to <info>contain a fire</info>") },
    {
      self:stands_in_for(type_smoker),
      locale.gettext("a place to <info>smoke or dry food</info> for preservation"),
    },
  }) do
    if purpose[1] then table.insert(purposes, purpose[2]) end
  end
  return purposes
end

---Why an item cannot be put up on a tile. Nil if it can.
---@param opts { pos: TripointBubMs, item: Item, furniture: FurnRaw }
---@return string?
function Character:deploy_obstacle(opts)
  local pos, name = opts.pos, opts.item:full_name()
  local map = gapi.get_map()
  if pos == self:get_pos_ms() then
    return locale.gettext("You attempt to become one with the furniture.  It doesn't work.")
  end
  local vehicle = map:get_vehicle_at(pos)
  if vehicle then
    local above = fill(locale.gettext("the %s"), vehicle:name())
    return fill(locale.gettext("The space under %s is too cramped to deploy a %s in."), above, name)
  end
  -- For example, dirt is 2 and long grass is 3.
  local cost = map:move_cost(pos)
  if cost ~= 2 and cost ~= 3 then return fill(locale.gettext("You can't deploy a %s there."), name) end
  if not map:get_furn_at(pos):str_id():is_null() then
    return locale.gettext("There is already furniture at that location.")
  end
  -- Items cannot lie under furniture that holds none.
  local holds_none = opts.furniture:has_flag("SEALED") or opts.furniture:has_flag("NOITEM")
  if holds_none and map:has_items_at(pos) then
    return locale.gettext("Can't put that here - items in the way.")
  end
end

---@type IuseFunctionTable
uses.deploy_furn = {
  read = function(given) return { furn_type = options_lib.required_text(given, "furn_type") } end,
  check = function(params)
    local furniture = params.options.furn_type
    if not FurnId.new(furniture):is_valid() then return ("no furniture `%s`"):format(furniture) end
  end,
  can_use = function(params)
    local item = params.item
    if item:is_container() and not item:is_container_empty() then
      return false, fill(locale.gettext("Empty the %s first."), item:full_name())
    end
    return true
  end,
  use = function(params)
    ---@type DeployFurnitureOptions
    local options = params.options
    local user, item = params.user, params.item
    if user:is_kept_by_riding() then return 0 end
    local pos = gapi.choose_adjacent(locale.gettext("Deploy where?"))
    if not pos then return 0 end
    local furniture = FurnId.new(options.furn_type)
    local obstacle = user:deploy_obstacle({ pos = pos, item = item, furniture = furniture:obj() })
    if obstacle then
      user:tell({ kind = MsgType.info, text = obstacle })
      return 0
    end

    local map = gapi.get_map()
    map:set_furn_at(pos, furniture:int_id())
    for name, value in pairs(item:vars_table()) do
      map:set_furn_var_at(pos, name, value)
    end
    -- C++ gave 2 moves here instead of taking 2 seconds, and players are used to it.
    user:mod_moves(2)
    return 1
  end,
  info = function(params)
    ---@type DeployFurnitureOptions
    local options = params.options
    local furniture = FurnId.new(options.furn_type):obj()
    local purposes = furniture:purposes()
    if #purposes == 0 then
      local text = locale.gettext("Can be <info>activated</info> to deploy as furniture (<stat>%s</stat>).")
      return fill(text, furniture:name())
    end
    local text = locale.gettext(
      "Can be <info>activated</info> to deploy as furniture (<stat>%s</stat>), which can then be used as %s."
    )
    return fill(text, furniture:name(), helpers.enumerate(purposes, "or"))
  end,
}

return uses
