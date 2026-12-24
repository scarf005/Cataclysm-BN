-- The pumps, the underground tank and the console of a gas station.

local common = require("lua/examine_common")
local add_choice, look, ter_name = common.add_choice, common.look, common.ter_name

local bionic_fingerhack = BionicDataId.new("bio_fingerhack")
local flag_gas_discount = JsonFlagId.new("GAS_DISCOUNT")
local item_cash_card = ItypeId.new("cash_card")
local item_electrohack = ItypeId.new("electrohack")
local trait_illiterate = MutationBranchId.new("ILLITERATE")
local ter_pump = TerId.new("t_gas_pump")
local ter_active_pump = TerId.new("t_gas_pump_a")
local ter_tank = TerId.new("t_gas_tank")

local pump_radius, tank_radius = 12, 24
-- In cents for each liter, by the level of the discount card, counted from none.
local prices = { 1400, 1320, 1200, 1000 }

-- The pump that the player chose, counted from 1. It is not saved.
local selected_pump = 1

---Text of the console, which only someone who can read understands.
---@param text string
---@return string
local on_screen = function(text)
  if not gapi.get_avatar():has_trait(trait_illiterate) then return text end
  return (
    text:gsub(".", function(char)
      local byte = char:byte() + gapi.rng(0, 5) - gapi.rng(0, 5)
      if byte < 32 or byte > 126 then return " " end
      -- A percent sign would start a format.
      return byte == 37 and "&" or string.char(byte)
    end)
  )
end

---@param pos TripointBubMs
---@return Item?
local liquid_at = function(pos)
  for _, item in ipairs(gapi.get_map():get_items_at(pos):items()) do
    if item:is_liquid() then return item end
  end
end

---The pumps of a station, in an order that stays the same.
---@param pos TripointBubMs
---@return TripointBubMs[]
local find_pumps = function(pos)
  return gapi.find_tiles({ pos = pos, radius = pump_radius, terrain = { ter_pump, ter_active_pump } })
end

---The nearest tank with fuel, or any tank if all are empty.
---@param pos TripointBubMs
---@return TripointBubMs? tank
---@return integer charges
local find_tank = function(pos)
  local tanks = gapi.find_tiles({ pos = pos, radius = tank_radius, terrain = { ter_tank } })
  local tank, charges, distance = tanks[1], 0, math.huge
  for _, tile in ipairs(tanks) do
    local fuel = liquid_at(tile)
    local tile_distance = coords.rl_dist(pos:raw(), tile:raw())
    if fuel and tile_distance < distance then
      tank, charges, distance = tile, fuel.charges, tile_distance
    end
  end
  return tank, charges
end

---Moves fuel between two tiles. Returns whether there was enough.
---@param opts { from: TripointBubMs, to: TripointBubMs, charges: integer }
---@return boolean
local move_fuel = function(opts)
  local map = gapi.get_map()
  local fuel = liquid_at(opts.from)
  if not fuel or fuel.charges < opts.charges then return false end
  map:add_item(opts.to, gapi.create_item(fuel:get_type(), opts.charges))
  fuel.charges = fuel.charges - opts.charges
  if fuel.charges < 1 then map:remove_item_at(opts.from, fuel) end
  return true
end

---Moves all fuel of the nearest tank to the pump that the player chose. Returns nil without a tank.
---@param pos TripointBubMs Tile of the console.
---@return boolean?
local route_fuel = function(pos)
  local tank, charges = find_tank(pos)
  if not tank then return nil end
  local pump = find_pumps(pos)[selected_pump]
  return pump ~= nil and move_fuel({ from = tank, to = pump, charges = charges })
end

---Level of the best discount card at hand, from 0 to 3.
---@param user Character
---@return integer
local find_discount = function(user)
  local best = 0
  for _, card in ipairs(user:all_items_with_flag(flag_gas_discount, false)) do
    for _, flag in ipairs(card:get_type():obj():get_flags()) do
      local level = tonumber(flag:str():match("^DISCOUNT_VALUE_(%d+)"))
      if level then best = math.max(best, math.floor(level)) end
    end
  end
  return best
end

---@param discount integer
---@return string
local discount_name = function(discount)
  if discount == 3 then return locale.gettext("Platinum member") end
  if discount == 2 then return locale.gettext("Gold member") end
  if discount == 1 then return locale.gettext("Silver member") end
  return locale.gettext("Beloved customer")
end

---@param user Character
---@return boolean
local can_hack = function(user)
  if user:has_trait(trait_illiterate) then return false end
  return user:has_charges(item_electrohack, 25)
    or user:has_bionic(bionic_fingerhack) and user:get_power_level():to_joule() > 24000
end

---The pump runs, and the player sees what their cash cards hold after it.
---@param user Character
local finish_payment = function(user)
  gapi.sound({
    pos = user:get_pos_ms(),
    volume = "50 dB",
    category = "activity",
    text = locale.gettext("Glug Glug Glug"),
    id = "tool",
    variant = "gaspump",
  })
  local money = gapi.format_money(user:charges_of(item_cash_card))
  gapi.add_msg(MsgType.info, string.format(locale.gettext("Your cash cards now hold %s."), money))
  user:mod_moves(-500)
end

---@class GasStation
---@field user Character
---@field pumps TripointBubMs[]
---@field tank TripointBubMs
---@field fuel integer Charges in the tank, 1000 for each liter.
---@field price integer Cents for each liter.

---@param station GasStation
local choose_pump = function(station)
  local menu = UiList.new()
  menu:text(on_screen(locale.gettext("Please choose gas pump:")))
  for i = 1, #station.pumps do
    add_choice(menu, { text = on_screen(locale.gettext("Pump ")) .. i })
  end
  menu:select(selected_pump - 1)
  local index = menu:query() + 1
  if not station.pumps[index] then return end
  selected_pump = index
  for i, pump in ipairs(station.pumps) do
    gapi.get_map():set_ter_at(pump, (i == index and ter_active_pump or ter_pump):int_id())
  end
end

---@param station GasStation
local buy_gas = function(station)
  local user, price = station.user, station.price
  local money = user:charges_of(item_cash_card)
  if money < price then
    gapi.popup(on_screen(locale.gettext("Not enough money, please refill your cash card.")))
    return
  end
  local maximum = math.min(money // price, station.fuel // 1000)
  local input = PopupInputStr.new()
  input:title(
    string.format(
      locale.gettext("How many liters of gasoline to buy?  Max: %d L.  (0 to cancel)"),
      maximum
    )
  )
  input:width(20)
  input:text(tostring(maximum))
  local liters = math.min(input:query_int(), maximum)
  local pump = station.pumps[selected_pump]
  if liters <= 0 or not pump then return end
  if not move_fuel({ from = station.tank, to = pump, charges = liters * 1000 }) then return end
  user:use_charges(item_cash_card, liters * price)
  finish_payment(user)
end

---@param station GasStation
local refund_gas = function(station)
  local user = station.user
  local card = user:get_item_with_id(item_cash_card, false)
  if not card then
    gapi.add_msg(locale.gettext("Never mind."))
    return
  end
  local pump = assert(station.pumps[selected_pump])
  local fuel = liquid_at(pump)
  if not fuel then
    gapi.popup(locale.gettext("Unable to refund, no fuel in pump."))
    return
  end
  local charges = fuel.charges
  move_fuel({ from = pump, to = station.tank, charges = charges })
  card:set_charges(card.charges + charges * station.price // 1000)
  finish_payment(user)
end

---The console sells fuel to a pump for the money on a cash card.
---@param params ExamineParams
local pay_gas = function(params)
  local user, pos = params.user, params.pos
  if user:has_trait(trait_illiterate) then
    gapi.popup(locale.gettext("You're illiterate, and can't read the screen."))
  end
  local pumps = find_pumps(pos)
  if #pumps == 0 then
    gapi.popup(on_screen(locale.gettext("Failure!  No gas pumps found!")))
    return
  end
  local tank, fuel = find_tank(pos)
  if not tank then
    gapi.popup(on_screen(locale.gettext("Failure!  No gas tank found!")))
    return
  end
  if fuel == 0 then
    gapi.popup(
      on_screen(locale.gettext("This station is out of fuel.  We apologize for the inconvenience."))
    )
    return
  end
  if selected_pump > #pumps then selected_pump = 1 end
  local discount = find_discount(user)
  local price = prices[discount + 1] or 1400
  ---@type GasStation
  local station = { user = user, pumps = pumps, tank = tank, fuel = fuel, price = price }

  local menu = UiList.new()
  menu:text(on_screen(locale.gettext("Welcome to AutoGas!")))
  add_choice(menu, { text = on_screen(locale.gettext("What would you like to do?")), enable = false })
  add_choice(menu, { text = on_screen(locale.gettext("Buy gas.")), hotkey = "b" })
  add_choice(menu, { text = on_screen(locale.gettext("Refund cash.")), hotkey = "r" })
  local pump_text = on_screen(locale.gettext("Current gas pump: ")) .. selected_pump
  add_choice(menu, { text = pump_text, enable = false })
  add_choice(menu, { text = on_screen(locale.gettext("Choose a gas pump.")), hotkey = "p" })
  local discount_text = on_screen(locale.gettext("Your discount: ")) .. on_screen(discount_name(discount))
  add_choice(menu, { text = discount_text, enable = false })
  local price_text = on_screen(locale.gettext("Your price per gasoline unit: ")) .. gapi.format_money(price)
  add_choice(menu, { text = price_text, enable = false })
  if can_hack(user) then add_choice(menu, { text = locale.gettext("Hack console."), hotkey = "h" }) end
  menu:select(1)

  local choice = menu:query()
  if choice == 1 then
    buy_gas(station)
  elseif choice == 2 then
    refund_gas(station)
  elseif choice == 4 then
    choose_pump(station)
  elseif choice == 7 then
    gapi.start_hacking(user, pos)
  end
end

---@param params ExamineParams
local gaspump = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  if not gapi.query_yn(string.format(locale.gettext("Use the %s?"), ter_name(map, pos))) then
    return look(params)
  end
  local fuel = liquid_at(pos)
  if not fuel or fuel.charges <= 0 then
    gapi.add_msg(MsgType.info, locale.gettext("Out of order."))
    return
  end
  -- Nimble hands spill less often, and less at once.
  local dexterity = user:get_dex()
  if common.one_in(10 + dexterity) then
    local type = fuel:get_type():obj()
    gapi.add_msg(
      MsgType.bad,
      string.format(locale.gettext("You accidentally spill the %s."), type:get_name(1))
    )
    local liter = math.max(1, type:charges_per_volume(Volume.from_liter(1)))
    local spilled = gapi.rng(1, liter * 8 // math.max(1, dexterity))
    map:add_item(user:get_pos_ms(), gapi.split_item(fuel, spilled))
  else
    gapi.handle_liquid_in_place({ item = fuel, radius = 1 })
  end
end

return { route_fuel = route_fuel, examine = { gaspump = gaspump, pay_gas = pay_gas } }
