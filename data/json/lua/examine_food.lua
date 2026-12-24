-- Examine actions of smoking racks and mills. `lua/iuse/furniture_timers.lua` ends what they start.

local common = require("lua/examine_common")
local furn_at, set_furn, tell = common.furn_at, common.set_furn, common.tell
local name_of, add_entry, ask_amount = common.name_of, common.add_entry, common.ask_amount

local flag_processing = JsonFlagId.new("PROCESSING")
local flag_smokable = JsonFlagId.new("SMOKABLE")
local item_charcoal = ItypeId.new("charcoal")
local item_embers = ItypeId.new("fake_smoke_plume")
local item_fire = ItypeId.new("fire")
local item_grist = ItypeId.new("fake_milling_item")

local pickup_range = 6
local min_charcoal = 100
local charcoal_per_liter = 25
local process_time = TimeDuration.from_hours(6)

---@class FoodMachine
---@field idle string
---@field active string
---@field room integer Milliliters of food that fit.
---@field timer ItypeId What lies in it while it works.

---@class FoodStation
---@field machine FoodMachine
---@field pos TripointBubMs
---@field active boolean
---@field known boolean False if the furniture is none of the machines, which then counts as the first one.

---@type FoodMachine[]
local racks = {
  { idle = "f_smoking_rack", active = "f_smoking_rack_active", room = 20000, timer = item_embers },
  { idle = "f_metal_smoking_rack", active = "f_metal_smoking_rack_active", room = 15000, timer = item_embers },
}
---@type FoodMachine[]
local mills = {
  { idle = "f_wind_mill", active = "f_wind_mill_active", room = 100000, timer = item_grist },
  { idle = "f_water_mill", active = "f_water_mill_active", room = 100000, timer = item_grist },
}

---@param machines FoodMachine[]
---@param pos TripointBubMs
---@return FoodStation
local machine_at = function(machines, pos)
  local id = furn_at(gapi.get_map(), pos)
  for _, machine in ipairs(machines) do
    if id == machine.idle or id == machine.active then
      return { machine = machine, pos = pos, active = id == machine.active, known = true }
    end
  end
  return { machine = assert(machines[1]), pos = pos, active = false, known = false }
end

---@param item Item
---@return boolean
local can_smoke = function(item) return item:has_flag(flag_smokable) end

---@param item Item
---@return boolean
local can_mill = function(item) return item:get_type():obj():slot_milling() ~= nil end

---@param item Item
---@return integer
local count_of = function(item) return item:is_stackable() and item.charges or 1 end

---@param id ItypeId
---@param count integer
---@return string
local type_name = function(id, count) return id:obj():get_name(count) end

---@param milliliters integer
---@return string
local volume_text = function(milliliters) return gapi.format_volume(Volume.from_milliliter(milliliters)) end

---@param text string
---@param color string
---@return string
local paint = function(text, color) return string.format("<color_%s>%s</color>", color, text) end

---A machine that works on nothing stops. Returns whether it did.
---@param station FoodStation
---@return boolean
local stop_if_empty = function(station)
  local map, machine, pos = gapi.get_map(), station.machine, station.pos
  local items = map:get_items_at(pos):items()
  local only_timer = #items == 1 and items[1]:get_type() == machine.timer
  if not only_timer and not (#items == 0 and station.active) then return false end
  local text = only_timer and string.format("%s was empty, and had %s!", machine.active, machine.timer:str())
    or string.format("%s was empty!", machine.active)
  gdebug.debugmsg(text)
  set_furn(pos, machine.idle)
  map:clear_items_at(pos)
  return true
end

---@class UnloadOptions
---@field pos TripointBubMs
---@field text string The message for each item.
---@field takes fun(item: Item): boolean

---Moves the items that `takes` accepts to the feet of the user.
---@param user Character
---@param opts UnloadOptions
local unload = function(user, opts)
  local map = gapi.get_map()
  for _, item in ipairs(map:get_items_at(opts.pos):items()) do
    if opts.takes(item) then
      local moves = user:handling_moves(item)
      gapi.add_msg(string.format(opts.text, name_of(item)))
      map:add_item(user:get_pos_ms(), map:detach_item_at(opts.pos, item))
      user:mod_moves(-moves)
    end
  end
end

---@class LoadOptions
---@field user Character
---@field pos TripointBubMs
---@field room integer Milliliters that are left in the machine.
---@field accepts fun(item: Item): boolean
---@field title string
---@field nothing string
---@field question string
---@field placed string

---Lets the user put fresh food from around them into a machine.
---@param opts LoadOptions
local load_food = function(opts)
  local user = opts.user
  local choices, by_name = {}, {}
  for _, item in ipairs(user:crafting_inventory():items_with(opts.accepts)) do
    local id = item:get_type()
    local name = type_name(id, 1)
    local choice = by_name[name]
    if not choice then
      choice = { id = id, name = name, count = 0 }
      by_name[name] = choice
      table.insert(choices, choice)
    end
    if choice.id == id and not item:is_rotten() then choice.count = choice.count + count_of(item) end
  end
  local offered = {}
  local menu = UiList.new()
  menu:text(opts.title)
  for _, choice in ipairs(choices) do
    if choice.count > 0 then
      table.insert(offered, choice)
      menu:add(#offered - 1, choice.name)
    end
  end
  if #offered == 0 then return tell(user, opts.nothing) end
  local chosen = offered[menu:query() + 1]
  if not chosen then return gapi.add_msg(MsgType.info, locale.gettext("Never mind.")) end

  local kind = chosen.id:obj()
  local volume = kind.volume:to_milliliter()
  if kind:is_stackable() then volume = -(-volume // kind.stack_size) end
  local fits = opts.room // volume
  local question = string.format(opts.question, kind:get_name(chosen.count))
  local amount = ask_amount(question, math.min(chosen.count, fits))
  if amount == 0 then
    return gapi.add_msg(MsgType.info, locale.gettext("Never mind."))
  elseif amount > chosen.count then
    return gapi.add_msg(MsgType.info, locale.gettext("You don't have that many."))
  elseif amount > fits then
    return gapi.add_msg(MsgType.info, locale.gettext("You can't place that many."))
  end

  local map = gapi.get_map()
  for _, item in ipairs(user:take_fresh_component(chosen.id, amount)) do
    user:mod_moves(-user:handling_moves(item))
    gapi.add_msg(MsgType.info, string.format(opts.placed, amount, type_name(item:get_type(), amount)))
    map:add_item_unchecked(opts.pos, item)
  end
  user:invalidate_crafting_inventory()
end

---Marks the food as being worked on and starts the timer.
---@param station FoodStation
---@param accepts fun(item: Item): boolean
local start = function(station, accepts)
  local map, machine, pos = gapi.get_map(), station.machine, station.pos
  for _, item in ipairs(map:get_items_at(pos):items()) do
    if accepts(item) then item:set_flag(flag_processing) end
  end
  set_furn(pos, machine.active)
  local clock = gapi.create_item(machine.timer, -1)
  clock:activate()
  clock:set_counter(process_time:to_turns())
  map:add_item_unchecked(pos, clock)
end

---@param volume integer milliliters
---@return integer
local charcoal_for = function(volume) return math.max(math.floor(volume / 1000 * charcoal_per_liter), min_charcoal) end

---@param pos TripointBubMs
---@return Item?
local charcoal_at = function(pos)
  for _, item in ipairs(gapi.get_map():get_items_at(pos):items()) do
    if item:get_type() == item_charcoal then return item end
  end
end

---@param user Character
---@param rack FoodStation
local light_rack = function(user, rack)
  local map, machine, pos = gapi.get_map(), rack.machine, rack.pos
  local volume = 0
  for _, item in ipairs(map:get_items_at(pos):items()) do
    if can_smoke(item) then
      volume = volume + item:volume():to_milliliter()
    elseif item:get_type() ~= item_charcoal then
      gapi.add_msg(locale.gettext("This rack already contains finished items."))
      return gapi.add_msg(locale.gettext("Remove them before firing the smoking rack again."))
    end
  end
  if volume > machine.room then
    gapi.add_msg(
      locale.gettext("This rack is overloaded with food, and it blocks the flow of smoke.  Remove some and try again.")
    )
    local text = locale.gettext("You think that you can load about %s %s in it.")
    return gapi.add_msg(string.format(text, volume_text(machine.room), gapi.volume_units_long()))
  end
  if not user:has_charges(item_fire, 1) then
    return gapi.add_msg(locale.gettext("This smoking rack is ready to be fired, but you have no fire source."))
  end
  local charcoal, burned = charcoal_at(pos), charcoal_for(volume)
  if not charcoal or not gapi.query_yn(locale.gettext("Fire the smoking rack?")) then return end
  user:use_charges(item_fire, 1)
  start(rack, can_smoke)
  if charcoal.charges <= burned then
    map:remove_item_at(pos, charcoal)
  else
    charcoal:mod_charges(-burned)
  end
  gapi.add_msg(locale.gettext("You light a small fire under the rack and it starts to smoke."))
end

---@param rack FoodStation
---@param left TimeDuration
local inspect_rack = function(rack, left)
  local text = {}
  if rack.active then
    table.insert(text, paint(locale.gettext("There's a smoking rack here.  It is lit and smoking."), "green") .. "\n")
    local hours, minutes = left:to_hours(), left:to_minutes() + 1
    if left:to_turns() > 0 and minutes > 60 then
      local message =
        locale.vgettext("It will finish smoking in about %d hour.", "It will finish smoking in about %d hours.", hours)
      table.insert(text, string.format(message, hours) .. "\n\n")
    elseif left:to_turns() > 0 and minutes > 30 then
      table.insert(text, locale.gettext("It will finish smoking in less than an hour.") .. "\n")
    elseif left:to_turns() > 0 then
      local message = locale.gettext("It should take about %d minutes to finish smoking.")
      table.insert(text, string.format(message, minutes) .. "\n ")
    end
  else
    table.insert(text, paint(locale.gettext("There's a smoking rack here."), "green") .. "\n")
  end
  table.insert(text, paint(locale.gettext("You inspect its contents and find: "), "green") .. "\n")
  local items = gapi.get_map():get_items_at(rack.pos):items()
  if #items == 0 then table.insert(text, locale.gettext("…that it is empty.")) end
  for _, item in ipairs(items) do
    if item:get_type() == item_embers then
      table.insert(text, "\n" .. paint(locale.gettext("You see some smoldering embers there."), "red") .. "\n")
    else
      table.insert(text, string.format("-> %s (%d)\n", type_name(item:get_type(), item.charges), item.charges))
    end
  end
  gapi.popup(table.concat(text))
end

---@param user Character
---@param pos TripointBubMs
---@return boolean
local has_charcoal_near = function(user, pos)
  if user:charges_of(item_charcoal) > 0 then return true end
  for _, tile in ipairs(gapi.get_map():points_in_radius(pos, pickup_range)) do
    local charcoal = tile ~= pos and charcoal_at(tile)
    if charcoal and charcoal.charges > 0 then return true end
  end
  return false
end

local examine = {}

---@param params ExamineParams
examine.smoker_options = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local rack = machine_at(racks, pos)
  local machine, active = rack.machine, rack.active
  local portable = machine == racks[2]
  if stop_if_empty(rack) then return end

  local volume, coal, has_food = 0, 0, false
  local left = TimeDuration.from_turns(0)
  for _, item in ipairs(map:get_items_at(pos):items()) do
    if item:get_type() == item_embers then
      left = TimeDuration.from_turns(item:get_counter())
    elseif item:get_type() ~= item_charcoal then
      has_food = true
      if can_smoke(item) then volume = volume + item:volume():to_milliliter() end
    end
  end
  local charcoal = charcoal_at(pos)
  if charcoal then coal = charcoal.charges end
  local missing = charcoal_for(volume) - coal

  local menu = UiList.new()
  menu:text(locale.gettext("What to do with the smoking rack:"))
  menu:desc_enabled(true)
  add_entry(menu, { id = 0, key = "i", text = locale.gettext("Inspect smoking rack") })
  if active then
    add_entry(menu, {
      id = 7,
      key = "x",
      text = locale.gettext("Quench burning charcoal"),
      desc = locale.gettext("Quenching will stop smoking process, but also destroy all used charcoal."),
    })
  else
    local light = locale.gettext("Light up and start smoking")
    if volume == 0 then
      light = locale.gettext("Light up and start smoking… insert some items for smoking first")
    elseif missing > 0 then
      light = locale.gettext("Light up and start smoking… need extra %d charges of charcoal"):format(missing)
    end
    add_entry(menu, {
      id = 1,
      key = "l",
      text = light,
      enabled = volume > 0 and missing <= 0,
      desc = locale.gettext("Light up the smoking rack and start smoking.  Smoking will take about 6 hours."),
    })
    local insert = locale.gettext("Insert items for smoking… smoking rack is full")
    if volume < machine.room then
      insert = locale
        .gettext("Insert items for smoking… remaining capacity is %s %s")
        :format(volume_text(machine.room - volume), gapi.volume_units_abbr())
    end
    add_entry(menu, {
      id = 2,
      key = "f",
      text = insert,
      enabled = volume < machine.room,
      desc = locale.gettext("Fill the smoking rack with raw meat, fish, sausages, hides, or other smokable items."),
    })
    if portable then add_entry(menu, { id = 8, key = "z", text = locale.gettext("Disassemble the smoking rack") }) end
    if has_food then add_entry(menu, { id = 4, key = "e", text = locale.gettext("Remove items from smoking rack") }) end
    local near = has_charcoal_near(user, pos)
    add_entry(menu, {
      id = 3,
      key = "r",
      text = near and locale.gettext("Reload with charcoal")
        or locale.gettext("Reload with charcoal… you don't have any"),
      enabled = near,
      desc = locale
        .gettext("You need %d charges of charcoal for %s %s of food.  Minimal amount of charcoal is %d charges.")
        :format(charcoal_per_liter, volume_text(1000), gapi.volume_units_long(), min_charcoal),
    })
  end
  if coal > 0 then
    local text = active and locale.gettext("Rake out %d excess charges of charcoal from smoking rack")
      or locale.gettext("Remove %d charges of charcoal from smoking rack")
    add_entry(menu, { id = 5, key = "c", text = text:format(coal) })
  end

  local choice = menu:query()
  local removed = locale.gettext("You remove %s from the rack.")
  if choice == 0 then
    inspect_rack(rack, left)
  elseif choice == 1 then
    if rack.known then return light_rack(user, rack) end
    gdebug.debugmsg(string.format("%s is not a smoking rack that can be lit", furn_at(map, pos)))
  elseif choice == 2 then
    for _, item in ipairs(map:get_items_at(pos):items()) do
      if not can_smoke(item) and item:get_type() ~= item_charcoal then
        gapi.add_msg(locale.gettext("This rack already contains finished items."))
        return gapi.add_msg(locale.gettext("Remove them before loading the smoking rack again."))
      end
    end
    load_food({
      user = user,
      pos = pos,
      room = machine.room - volume,
      accepts = can_smoke,
      title = locale.gettext("Load smoking rack with what kind of item?"),
      nothing = locale.gettext("You don't have any food that can be smoked."),
      question = locale.gettext("Insert how many %s into the rack?"),
      placed = locale.gettext("You carefully place %s %s in the rack."),
    })
  elseif choice == 3 then
    gapi.call_builtin_examine("reload_furniture", user, pos)
  elseif choice == 4 then
    unload(user, { pos = pos, text = removed, takes = function(item) return item:get_type() ~= item_charcoal end })
  elseif choice == 5 then
    unload(user, { pos = pos, text = removed, takes = function(item) return item:get_type() == item_charcoal end })
  elseif choice == 7 then
    set_furn(pos, machine.idle)
    gapi.add_msg(MsgType.info, locale.gettext("You stop the smoking process."))
  elseif choice == 8 then
    gapi.call_builtin_examine("deployed_furniture", user, pos)
  else
    gapi.add_msg(MsgType.info, locale.gettext("Never mind."))
  end
end

---@param user Character
---@param mill FoodStation
local start_mill = function(user, mill)
  local map, machine, pos = gapi.get_map(), mill.machine, mill.pos
  local volume = 0
  for _, item in ipairs(map:get_items_at(pos):items()) do
    if not can_mill(item) then
      local text = locale.gettext("This mill contains %s, which can't be milled!")
      gapi.add_msg(MsgType.bad, string.format(text, item:tname(1, false, 0)))
      gapi.add_msg(string.format(locale.gettext("You remove the %s from the mill."), name_of(item)))
      user:mod_moves(-user:handling_moves(item))
      map:add_item(user:get_pos_ms(), map:detach_item_at(pos, item))
      return
    end
    volume = volume + item:volume():to_milliliter()
  end
  if volume > machine.room then
    gapi.add_msg(
      locale.gettext(
        "This mill is overloaded with products, and the millstone can't turn.  Remove some and try again."
      )
    )
    local text = locale.pgettext("volume units", "You think that you can load about %s %s in it.")
    return gapi.add_msg(string.format(text, volume_text(machine.room), gapi.volume_units_long()))
  end
  start(mill, can_mill)
  gapi.add_msg(locale.gettext("You remove the brake on the millstone and it slowly starts to turn."))
end

---@param mill FoodStation
---@param left TimeDuration
local inspect_mill = function(mill, left)
  local text = {}
  if mill.active then
    table.insert(text, paint(locale.gettext("There's a mill here.  It is turning and milling."), "green") .. "\n")
    if left:to_turns() > 0 then
      local message = locale.gettext("It should take about %s to finish milling.")
      table.insert(text, string.format(message, left:to_clipped_string()) .. "\n")
    end
  else
    table.insert(text, paint(locale.gettext("There's a mill here."), "green") .. "\n")
  end
  table.insert(text, paint(locale.gettext("You inspect its contents and find: "), "green") .. "\n\n")
  local items = gapi.get_map():get_items_at(mill.pos):items()
  if #items == 0 then table.insert(text, locale.gettext("…that it is empty.")) end
  local found = {}
  for _, item in ipairs(items) do
    if item:get_type() == item_grist then
      local message = locale.gettext("You see that the milling process is not yet complete.")
      table.insert(text, "\n" .. paint(message, "red") .. "\n")
    else
      local count = count_of(item)
      local amount = count > 1 and string.format(" (%d)", count) or ""
      table.insert(found, string.format("-> %s%s\n", type_name(item:get_type(), count), amount))
    end
  end
  gapi.popup(table.concat(text) .. table.concat(found))
end

---@param params ExamineParams
examine.quern_examine = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local mill = machine_at(mills, pos)
  local machine, active = mill.machine, mill.active
  local in_current = map:has_flag_at("CURRENT", pos) and not map:has_flag_at("DEEP_WATER", pos)
  if machine == mills[2] and not active and not in_current then
    return gapi.add_msg(locale.gettext("The water mill needs to be over shallow flowing water to work."))
  end
  if mill.known and machine == mills[1] and not active and map:is_sheltered(pos) then
    return gapi.add_msg(locale.gettext("The wind mill needs to be outside in the wind to work."))
  end
  if stop_if_empty(mill) then return end

  local volume, has_food = 0, false
  local left = TimeDuration.from_turns(0)
  for _, item in ipairs(map:get_items_at(pos):items()) do
    if item:get_type() == item_grist then
      left = TimeDuration.from_turns(item:get_counter())
    else
      has_food = true
      volume = volume + item:volume():to_milliliter()
    end
  end

  local menu = UiList.new()
  menu:text(locale.gettext("What to do with the mill?"))
  menu:desc_enabled(true)
  add_entry(menu, { id = 0, key = "i", text = locale.gettext("Inspect mill") })
  if active then
    add_entry(menu, {
      id = 4,
      key = "x",
      text = locale.gettext("Apply brake to mill"),
      desc = locale.gettext("Applying the brake will stop milling process."),
    })
  else
    add_entry(menu, {
      id = 1,
      key = "r",
      text = volume > 0 and locale.gettext("Remove brake and start milling")
        or locale.gettext("Remove brake and start milling… insert some products for milling first"),
      enabled = volume > 0,
      desc = locale
        .gettext("Remove brake and start milling, milling will take about %s.")
        :format(tostring(process_time)),
    })
    local insert = locale.gettext("Insert products for milling… mill is full")
    if volume < machine.room then
      insert = locale
        .gettext("Insert products for milling… remaining capacity is %s %s")
        :format(volume_text(machine.room - volume), gapi.volume_units_abbr())
    end
    add_entry(menu, {
      id = 2,
      key = "p",
      text = insert,
      enabled = volume < machine.room,
      desc = locale.gettext("Fill the mill with starchy products such as wheat, barley or oats."),
    })
    if has_food then add_entry(menu, { id = 3, key = "e", text = locale.gettext("Remove products from mill") }) end
  end

  local choice = menu:query()
  if choice == 0 then
    inspect_mill(mill, left)
  elseif choice == 1 then
    if mill.known then return start_mill(user, mill) end
    gdebug.debugmsg(string.format("%s is not a mill that can be started", furn_at(map, pos)))
  elseif choice == 2 then
    load_food({
      user = user,
      pos = pos,
      room = machine.room - volume,
      accepts = can_mill,
      title = locale.gettext("Load mill with what kind of product?"),
      nothing = locale.gettext("You don't have any materials that can be milled."),
      question = locale.gettext("Insert how many %s into the mill?"),
      placed = locale.pgettext("item amount and name", "You carefully place %s %s in the mill."),
    })
  elseif choice == 3 then
    local removed = locale.gettext("You remove %s from the mill.")
    unload(user, { pos = pos, text = removed, takes = function() return true end })
  elseif choice == 4 then
    set_furn(pos, machine.idle)
    gapi.add_msg(MsgType.info, locale.gettext("You stop the milling process."))
  else
    gapi.add_msg(MsgType.info, locale.gettext("Never mind."))
  end
end

return examine
