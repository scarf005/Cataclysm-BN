-- Examine actions of kegs, tanks, taps and other sources of liquid, by the name that terrain and
-- furniture give in `examine_action`.

local common = require("lua/examine_common")
local furn_name, look, fill, one_in = common.furn_name, common.look, common.fill, common.one_in
local menu = require("lua/examine_menu")

local item_hose = ItypeId.new("hose")
local item_plumber_toolkit = ItypeId.new("plumber_toolkit")
local assigned_liquid_var = "fluid_grid_assigned_liquid"

local moves_per_turn = 100
local drink_time = TimeDuration.from_seconds(5)
local fill_time = TimeDuration.from_seconds(10)

local examine = {}

---@class KegContext
---@field user Character
---@field map Map
---@field pos TripointBubMs
---@field name string Name of the keg.
---@field furn FurnIntId
---@field in_grid boolean

---@class GridLiquid
---@field type ItypeId
---@field stored Volume
---@field capacity Volume
---@field color string

---@class DrinkChoice
---@field type ItypeId
---@field rot number Relative rot of the oldest one.

---@param text string
local info = function(text) gapi.add_msg(MsgType.info, text) end

---@param type ItypeId
---@return string
local type_name = function(type) return type:obj():get_name(1) end

---@param a ItypeId?
---@param b ItypeId?
---@return boolean
local same_type = function(a, b) return a ~= nil and b ~= nil and a:str() == b:str() end

---@param text string
---@param type ItypeId
---@return string
local with_type = function(text, type) return string.format(text, type_name(type)) end

---@param user Character
---@param time TimeDuration
local spend = function(user, time) user:mod_moves(-time:to_turns() * moves_per_turn) end

---@param pos TripointBubMs
---@return ItypeId?
local assigned_liquid = function(pos)
  local id = gapi.get_map():get_furn_var_at(pos, assigned_liquid_var)
  return id ~= "" and ItypeId.new(id) or nil
end

---Says what is missing for a requirement. Returns nil if something is.
---@param user Character
---@param id string
---@return RequirementData?
local find_requirement = function(user, id)
  local requirement = assert(requirements.get(id))
  if user:has_requirement(requirement) then return requirement end
  gapi.popup(requirement:list_missing())
end

---The liquids of a grid that a kind of furniture can take.
---@param furn FurnIntId
---@param liquids GridLiquid[]
---@return ItypeId[]
local allowed_liquids = function(furn, liquids)
  local allowed = {}
  for _, liquid in ipairs(liquids) do
    if fluid_grid.allows_liquid(furn, liquid.type) then allowed[#allowed + 1] = liquid.type end
  end
  return allowed
end

---Lets the player do something with the liquid of a grid, as if it lay on the tile.
---@param pos TripointBubMs
---@param type ItypeId
local dispense = function(pos, type)
  fluid_grid.use_liquid(pos, {
    type = type,
    ---@param liquid Item
    use = function(liquid) gapi.handle_liquid_in_place({ item = liquid }) end,
  })
end

---Assigns a tank or fixture to a liquid. Returns whether it worked.
---@param params ExamineParams
---@param type ItypeId
---@return boolean
local assign = function(params, type)
  local requirement = find_requirement(params.user, "fluid_grid_assign")
  if not requirement or not fluid_grid.set_assigned_liquid(params.pos, type) then return false end
  params.user:use_requirement(requirement)
  return true
end

---Undoes `assign` and gives the hose back. Returns nil if something is missing, else whether it worked.
---@param params ExamineParams
---@return boolean?
local unassign = function(params)
  local requirement = find_requirement(params.user, "fluid_grid_unassign")
  if not requirement then return nil end
  if not fluid_grid.unassign_liquid(params.pos) then return false end
  params.user:add_item(gapi.create_item(item_hose, -1))
  params.user:use_requirement(requirement)
  return true
end

---The carried liquids that pass a filter, one entry for each type.
---@param user Character
---@param is_wanted fun(type: ItypeId): boolean
---@return DrinkChoice[]
local carried_drinks = function(user, is_wanted)
  local drinks, by_type = {}, {}
  ---@param item Item
  local filter = function(item) return item:is_liquid() and is_wanted(item:get_type()) end
  for _, item in ipairs(user:items_with(filter)) do
    local id = item:get_type():str()
    local drink = by_type[id]
    if not drink then
      drink = { type = item:get_type(), rot = 0 }
      by_type[id] = drink
      drinks[#drinks + 1] = drink
    end
    drink.rot = math.max(drink.rot, item:get_relative_rot())
  end
  return drinks
end

---@param keg_name string
---@param drinks DrinkChoice[]
---@return DrinkChoice?
local choose_drink = function(keg_name, drinks)
  if #drinks > 1 then
    local names = {}
    for i, drink in ipairs(drinks) do
      names[i] = type_name(drink.type)
    end
    local index = menu.pick(locale.gettext("Store which drink?"), names)
    return index and drinks[index] or nil
  end
  local drink = assert(drinks[1])
  local question = fill(locale.gettext("Fill the %1$s with %2$s?"), keg_name, type_name(drink.type))
  if gapi.query_yn(question) then return drink end
end

---@param pos TripointBubMs
---@param is_wanted fun(item: Item): boolean
---@return Item?
local find_item = function(pos, is_wanted)
  for _, item in ipairs(gapi.get_map():get_items_at(pos):items()) do
    if is_wanted(item) then return item end
  end
end

---Moves everything but the first liquid next to the keg, since the keg takes no other items.
---@param keg KegContext
local keep_one_liquid = function(keg)
  local map, pos = keg.map, keg.pos
  local stack = map:get_items_at(pos)
  -- What is put into this furniture lands next to it.
  map:set_furn_at(pos, FurnId.new("f_no_item"):int_id())
  local kept = false
  for _, item in ipairs(stack:items()) do
    if item:is_liquid() and not kept then
      kept = true
    else
      stack:insert(map:detach_item_at(pos, item))
    end
  end
  map:set_furn_at(pos, keg.furn)
end

---@param keg KegContext
---@param variant FurnIntId
local connect_to_grid = function(keg, variant)
  local map, pos = keg.map, keg.pos
  keep_one_liquid(keg)
  local liquid = find_item(pos, function(item) return item:is_liquid() end)
  if liquid and not fluid_grid.confirm_mixing(pos, liquid:get_type()) then return end

  map:set_furn_at(pos, variant)
  fluid_grid.on_structure_changed(pos)
  if liquid and fluid_grid.assign_tank(pos, liquid:get_type()) then
    local added = fluid_grid.add_liquid(pos, { type = liquid:get_type(), charges = liquid.charges })
    liquid.charges = liquid.charges - added
    if liquid.charges <= 0 then map:remove_item_at(pos, liquid) end
  end
  info(string.format(locale.gettext("You connect the %s to the fluid grid."), keg.name))
end

---@param keg KegContext
---@param variant FurnIntId
local disconnect_from_grid = function(keg, variant)
  if not fluid_grid.disconnect_tank(keg.pos) then
    info(locale.gettext("The rest of the fluid grid cannot hold this tank's liquid."))
    return
  end
  keg.map:set_furn_at(keg.pos, variant)
  fluid_grid.on_structure_changed(keg.pos)
  info(string.format(locale.gettext("You disconnect the %s from the fluid grid."), keg.name))
end

---What a plumber can do with this keg.
---@param keg KegContext
---@return ExamineMenuEntry[]
local plumbing_entries = function(keg)
  local entries = {}
  if not keg.user:has_item_with_id(item_plumber_toolkit, false) then return entries end
  local connected = not keg.in_grid and fluid_grid.get_connected_variant(keg.furn)
  if connected then
    entries[#entries + 1] = {
      text = locale.gettext("Add to fluid grid"),
      run = function() connect_to_grid(keg, connected) end,
    }
  end
  local disconnected = fluid_grid.get_disconnected_variant(keg.furn)
  if disconnected then
    entries[#entries + 1] = {
      text = locale.gettext("Disconnect from fluid grid"),
      run = function() disconnect_from_grid(keg, disconnected) end,
    }
  end
  return entries
end

---Lists liquids with how much of them the grid holds.
---@param liquids GridLiquid[]
local list_liquids = function(liquids)
  for _, liquid in ipairs(liquids) do
    local amount = gapi.format_volume(liquid.stored) .. " / " .. gapi.format_volume(liquid.capacity)
    local text =
      fill(locale.gettext("%1$s: %2$s %3$s."), type_name(liquid.type), amount, gapi.volume_units_abbr())
    info(string.format("<color_%s>%s</color>", liquid.color, text))
  end
end

---@param keg KegContext
local fill_grid_from_inventory = function(keg)
  local user, pos = keg.user, keg.pos
  local drinks = carried_drinks(user, function(type) return fluid_grid.tank_allows_liquid(pos, type) end)
  if #drinks == 0 then
    info(string.format(locale.gettext("You don't have any liquids to fill the %s with."), keg.name))
    return
  end
  local drink = choose_drink(keg.name, drinks)
  if not drink or not fluid_grid.confirm_mixing(pos, drink.type) then return end
  if not fluid_grid.assign_tank(pos, drink.type) then
    info(locale.gettext("This tank is assigned to a different liquid."))
    return
  end
  local added = fluid_grid.add_liquid(pos, { type = drink.type, charges = user:charges_of(drink.type) })
  if added <= 0 then
    info(string.format(locale.gettext("The %s cannot hold any more liquid."), keg.name))
    return
  end
  user:use_charges(drink.type, added)
  gapi.add_msg(fill(locale.gettext("You fill the %1$s with %2$s."), keg.name, type_name(drink.type)))
  spend(user, fill_time)
end

---A tank that is part of a fluid grid.
---@param keg KegContext
---@param universal boolean Whether it takes every liquid, so that the player has to assign one.
local examine_grid_tank = function(keg, universal)
  local user, pos = keg.user, keg.pos
  local params = { user = user, pos = pos }
  local storage = fluid_grid.get_storage(pos)
  local allowed = allowed_liquids(keg.furn, storage.liquids)
  local assigned = universal and assigned_liquid(pos) or nil
  ---@param type ItypeId
  ---@return boolean
  local can_dispense = function(type)
    return fluid_grid.allows_liquid(keg.furn, type) and (not universal or same_type(assigned, type))
  end

  ---@type ExamineMenuEntry[]
  local entries = {}
  for _, type in ipairs(allowed) do
    if can_dispense(type) then
      entries[#entries + 1] = {
        text = with_type(locale.gettext("Dispense or dump %s"), type),
        run = function() dispense(pos, type) end,
      }
      if gapi.create_item(type, 1):is_comestible() then
        entries[#entries + 1] = {
          text = with_type(locale.gettext("Have a drink of %s"), type),
          run = function()
            local used = fluid_grid.use_liquid(pos, {
              type = type,
              ---@param liquid Item
              use = function(liquid) user:eat(liquid) end,
            })
            if used > 0 then spend(user, drink_time) end
          end,
        }
      end
    end
  end
  if #entries == 0 then
    info(
      storage.stored:to_milliliter() > 0
          and universal
          and not assigned
          and locale.gettext("The fluid grid has liquid, but this tank has no liquid assigned to dispense.")
        or locale.gettext("It is empty.")
    )
  end

  if assigned then
    entries[#entries + 1] = {
      text = locale.gettext("Unassign tank"),
      run = function()
        local done = unassign(params)
        if done then
          info(string.format(locale.gettext("You unassign the %s."), keg.name))
        elseif done == false then
          info(locale.gettext("The rest of the fluid grid cannot hold this tank's liquid."))
        end
      end,
    }
  elseif universal then
    for _, type in ipairs(allowed) do
      entries[#entries + 1] = {
        text = with_type(locale.gettext("Set dispensing liquid to %s"), type),
        run = function()
          if assign(params, type) then info(with_type(locale.gettext("This tank is now assigned to dispense %s."), type)) end
        end,
      }
    end
  end
  entries[#entries + 1] =
    { text = locale.gettext("Fill"), run = function() fill_grid_from_inventory(keg) end }
  entries[#entries + 1] = {
    text = locale.gettext("Examine"),
    run = function()
      info(
        fill(
          locale.gettext("Fluid grid storage: %1$s/%2$s %3$s."),
          gapi.format_volume(storage.stored),
          gapi.format_volume(storage.capacity),
          gapi.volume_units_abbr()
        )
      )
      local dispensable = {}
      for _, liquid in ipairs(storage.liquids) do
        if can_dispense(liquid.type) then dispensable[#dispensable + 1] = liquid end
      end
      info(locale.gettext("This tank can dispense:"))
      if #dispensable == 0 then
        info(
          universal and not assigned and locale.gettext("No liquid is assigned to this tank.")
            or locale.gettext("No dispensable liquid is stored in the fluid grid.")
        )
      end
      list_liquids(dispensable)
      info(locale.gettext("Liquids stored in the fluid grid:"))
      if #storage.liquids == 0 then info(locale.gettext("The fluid grid is empty.")) end
      list_liquids(storage.liquids)
    end,
  }
  for _, entry in ipairs(plumbing_entries(keg)) do
    entries[#entries + 1] = entry
  end
  menu.run_menu(locale.gettext("Select an action"), entries)
end

---@param keg KegContext
local fill_empty_keg = function(keg)
  local user = keg.user
  local drinks = carried_drinks(user, function() return true end)
  if #drinks == 0 then
    info(string.format(locale.gettext("You don't have any drinks to fill the %s with."), keg.name))
    return
  end
  local choice = choose_drink(keg.name, drinks)
  if not choice then return end

  keep_one_liquid(keg)
  local capacity = gapi.get_keg_capacity(keg.pos)
  local held = user:charges_of(choice.type)
  local drink =
    gapi.create_old_item({ type = choice.type, age = gapi.current_turn() - gapi.start_of_cataclysm() })
  drink:set_relative_rot(choice.rot)
  drink.charges = 0
  local full = false
  while drink.charges < held and not full do
    drink.charges = drink.charges + 1
    full = capacity <= drink:volume()
  end
  user:use_charges(choice.type, drink.charges)
  local text = full and locale.gettext("You completely fill the %1$s with %2$s.")
    or locale.gettext("You fill the %1$s with %2$s.")
  gapi.add_msg(fill(text, keg.name, type_name(choice.type)))
  spend(user, fill_time)
  keg.map:clear_items_at(keg.pos)
  keg.map:add_item_unchecked(keg.pos, drink)
end

---The entries for a keg with a drink in it.
---@param keg KegContext
---@param drink Item
---@return ExamineMenuEntry[]
local drink_entries = function(keg, drink)
  local user, pos = keg.user, keg.pos
  local full_name = drink:tname(1, true, 0)
  local type = drink:get_type()
  local say_empty = function()
    local text = locale.gettext("You squeeze the last drops of %1$s from the %2$s.")
    gapi.add_msg(fill(text, full_name, keg.name))
  end
  return {
    {
      text = string.format(locale.gettext("Dispense or dump %s"), full_name),
      enable = drink:is_liquid(),
      run = function()
        if gapi.handle_liquid_in_place({ item = drink }) then say_empty() end
      end,
    },
    {
      text = locale.gettext("Have a drink"),
      enable = drink:is_food() and drink:is_liquid(),
      run = function()
        if not user:eat(drink) then return end
        local left = 0
        for _, item in ipairs(keg.map:get_items_at(pos):items()) do
          left = left + item.charges
        end
        if left == 0 then
          say_empty()
          keg.map:clear_items_at(pos)
        end
        spend(user, drink_time)
      end,
    },
    {
      text = locale.gettext("Refill"),
      run = function()
        if gapi.get_keg_capacity(pos) <= drink:volume() then
          gapi.add_msg(string.format(locale.gettext("The %s is completely full."), keg.name))
          return
        end
        local held = user:charges_of(type)
        if held < 1 then
          local text = locale.gettext("You don't have any %1$s to fill the %2$s with.")
          info(fill(text, type_name(type), keg.name))
          return
        end
        local rest = gapi.pour_into_keg(pos, gapi.create_item(type, held)) --[[@as Item?]]
        if rest then held = held - rest.charges end
        user:use_charges(type, held)
        gapi.add_msg(fill(locale.gettext("You fill the %1$s with %2$s."), keg.name, type_name(type)))
        spend(user, fill_time)
      end,
    },
    {
      text = locale.gettext("Examine"),
      run = function()
        local capacity = gapi.get_keg_capacity(pos):to_milliliter()
        local percent = drink:volume():to_milliliter() * 100.0 / capacity
        info(
          string.format(locale.gettext("It contains %s (%d), %0.f%% full."), full_name, drink.charges, percent)
        )
      end,
    },
  }
end

---Whether a keg holds a drink and nothing that has contents of its own.
---@param items Item[]
---@return boolean
local holds_drink = function(items)
  local found = false
  for _, item in ipairs(items) do
    if not item:is_container_empty() then return false end
    found = found or item:is_liquid()
  end
  return found
end

---@param params ExamineParams
examine.keg = function(params)
  look(params)
  local map, pos = gapi.get_map(), params.pos
  local furn = map:get_furn_at(pos)
  local grid = fluid_grid.get_furniture_data(furn)
  local in_grid = grid ~= nil and grid.capacity ~= nil
  local name = furn_name(map, pos)
  ---@type KegContext
  local keg = { user = params.user, map = map, pos = pos, name = name, furn = furn, in_grid = in_grid }
  if grid and in_grid then
    examine_grid_tank(keg, grid.universal)
    return
  end

  local entries = plumbing_entries(keg)
  if not holds_drink(map:get_items_at(pos):items()) then
    info(locale.gettext("It is empty."))
    if #entries == 0 then
      fill_empty_keg(keg)
      return
    end
    entries[#entries + 1] = { text = locale.gettext("Fill"), run = function() fill_empty_keg(keg) end }
    menu.run_menu(locale.gettext("Select an action"), entries)
    return
  end

  keep_one_liquid(keg)
  local choices = drink_entries(keg, map:get_items_at(pos):only_item())
  for _, entry in ipairs(entries) do
    choices[#choices + 1] = entry
  end
  menu.run_menu(locale.gettext("Select an action"), choices)
end

---A tap or drain for the liquids that the player assigned to it.
---@param params ExamineParams
---@param liquids ItypeId[]
local use_assigned_fixture = function(params, liquids)
  local pos = params.pos
  local name = furn_name(gapi.get_map(), pos)
  local assigned = assigned_liquid(pos)
  if #liquids == 0 and not assigned then
    info(string.format(locale.gettext("The %s is dry."), name))
    return
  end

  ---@type ExamineMenuEntry[]
  local entries = {}
  for _, type in ipairs(liquids) do
    if not assigned then
      entries[#entries + 1] = {
        text = with_type(locale.gettext("Assign fixture to %s"), type),
        run = function()
          if not assign(params, type) then return end
          info(fill(locale.gettext("The %1$s is now assigned to dispense %2$s."), name, type_name(type)))
        end,
      }
    elseif same_type(assigned, type) then
      entries[#entries + 1] = {
        text = with_type(locale.gettext("Dispense %s"), type),
        run = function() dispense(pos, type) end,
      }
    end
  end
  if assigned then
    entries[#entries + 1] = {
      text = locale.gettext("Unassign fixture"),
      run = function()
        if unassign(params) then info(string.format(locale.gettext("You unassign the %s."), name)) end
      end,
    }
  end
  menu.run_menu(locale.gettext("Select an action"), entries)
end

---@param params ExamineParams
local use_fixture = function(params)
  local map, pos = gapi.get_map(), params.pos
  local furn = map:get_furn_at(pos)
  local grid = fluid_grid.get_furniture_data(furn)
  if not grid or grid.role ~= "fixture" then
    info(locale.gettext("It is not connected to a fluid grid fixture."))
    return
  end
  local name = furn_name(map, pos)
  if not grid.allows_output then
    info(string.format(locale.gettext("The %s has no usable output."), name))
    return
  end
  local liquids = allowed_liquids(furn, fluid_grid.get_storage(pos).liquids)
  if not grid.universal then
    use_assigned_fixture(params, liquids)
    return
  end

  if #liquids == 0 then
    info(string.format(locale.gettext("The %s is dry."), name))
    return
  end
  local names = {}
  for i, type in ipairs(liquids) do
    names[i] = type_name(type)
  end
  local index = #liquids == 1 and 1 or menu.pick(locale.gettext("Select a liquid"), names)
  if index then dispense(pos, assert(liquids[index])) end
end

---@param params ExamineParams
examine.fluid_grid_fixture = function(params)
  if gapi.get_map():get_items_at(params.pos):count() == 0 then
    use_fixture(params)
    return
  end
  menu.run_menu(locale.gettext("Select an action"), {
    {
      text = locale.gettext("Get items"),
      hotkey = "g",
      run = function()
        look(params)
        gapi.pick_up_at(params.pos)
      end,
    },
    { text = locale.gettext("Use fixture"), hotkey = "w", run = function() use_fixture(params) end },
  })
end

---Toilet water is poisonous in two of three draws.
---@param params ExamineParams
examine.toilet = function(params)
  local water = find_item(params.pos, function(item) return item:get_type():str() == "water" end)
  if not water then
    info(locale.gettext("This toilet is empty."))
  elseif not water:is_liquid() then
    info(locale.gettext("The toilet water is frozen solid!"))
  else
    water.poison = one_in(3) and 0 or gapi.rng(1, 3)
    gapi.handle_liquid_in_place({ item = water })
  end
end

-- map::water_from tells these three apart by name: which liquid the tile gives, and its poison.

---@param params ExamineParams
examine.water_source = function(params) gapi.handle_liquid_source(params.pos) end
examine.clean_water_source = examine.water_source
examine.liquid_source = examine.water_source

return examine
