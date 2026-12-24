-- Uses of radio controls, radio-controlled cars and vehicle remotes, by the id that items name in `use_action`.

local helpers = require("lua/iuse/helpers")
local pick = require("lua/iuse/menus").pick
local charges_to_use, name_of, tell = helpers.charges_to_use, helpers.name_of, helpers.tell

local flag_bomb = JsonFlagId.new("BOMB")
local flag_radio_activation = JsonFlagId.new("RADIO_ACTIVATION")
local flag_radio_controlled = JsonFlagId.new("RADIO_CONTROLLED")
local flag_radiocar_item = JsonFlagId.new("RADIOCARITEM")
local item_radio_car = ItypeId.new("radio_car")
local item_radio_car_on = ItypeId.new("radio_car_on")
local skill_computer = SkillId.new("computer")
local trait_wayfarer = MutationBranchId.new("WAYFARER")
local trait_wayfarer_self = MutationBranchId.new("WAYFARER_SELF")

local uses = {}

---@param item Item
---@return Item?
local bomb_of = function(item)
  for _, content in ipairs(item:get_contents()) do
    if content:has_flag(flag_radiocar_item) then return content end
  end
end

---@param user Character
---@param car Item
local arm_car = function(user, car)
  local bomb = user:is_avatar()
      and gapi.choose_item({
        title = locale.gettext("Arm what?"),
        ---@param item Item
        filter = function(item) return item:has_flag(flag_radiocar_item) end,
      })
    or nil
  if not bomb then
    tell(user, { kind = MsgType.info, text = locale.gettext("You do not have that item!") })
    return
  end
  if bomb:volume() > Volume.from_milliliter(1250) and bomb:weight() > Mass.from_kilogram(2) then
    local text = locale.gettext("Your %s is too heavy or bulky for this RC car.")
    tell(user, { text = string.format(text, name_of(bomb)) })
    return
  end
  user:mod_moves(-300)
  tell(user, { text = string.format(locale.gettext("You armed your RC car with %s."), name_of(bomb)) })
  car:put_in(bomb:detach())
end

---@param params ItemUseParams
uses.RADIOCAR = function(params)
  local user, car = params.user, params.item
  local bomb = bomb_of(car)
  local chosen = pick(locale.gettext("Using RC car:"), {
    locale.gettext("Turn on"),
    bomb and name_of(bomb) or locale.gettext("Put a bomb to car"),
  })
  if not chosen then return 0 end
  if chosen == 1 then
    if not car:ammo_sufficient() then
      tell(user, { text = locale.gettext("The RC car's batteries seem to be dead.") })
      return 0
    end
    car:convert(item_radio_car_on)
    car:activate()
    tell(user, {
      text = locale.gettext("You turned on your RC car, now place it on ground, and use radio control to play."),
    })
    return 0
  end
  if bomb then
    user:mod_moves(-200)
    user:assign_invlet(bomb)
    user:add_item(bomb:detach())
    tell(user, { text = locale.gettext("You disarmed your RC car.") })
  else
    arm_car(user, car)
  end
  return charges_to_use(car)
end

uses.RADIOCARON = {
  ---@param params ItemUseParams
  use = function(params)
    local car = params.item
    if not car:ammo_sufficient() then
      -- The car has another use, which would keep it on.
      car:deactivate()
      return 0
    end
    if pick(locale.gettext("What to do with activated RC car?"), { locale.gettext("Turn off") }) then
      car:convert(item_radio_car)
      car:deactivate()
      tell(params.user, { text = locale.gettext("You turned off your RC car.") })
    end
    return charges_to_use(car)
  end,
  ---@param params ItemUseParams
  on_tick = function(params)
    gapi.sound({
      pos = params.pos,
      volume = "50 dB",
      category = "movement",
      movement = true,
      text = locale.gettext("buzzz…"),
      id = "misc",
      variant = "rc_car_drives",
    })
  end,
}

---Lets the player choose a car on this level, and steers it instead of the avatar from then on.
---@param params ItemUseParams
local take_car = function(params)
  local user, map = params.user, gapi.get_map()
  local cars = gapi.get_items_if({
    pos = user:get_pos_ms(),
    radius = map:get_map_size(),
    flags = { flag_radio_controlled },
  })
  if #cars == 0 then
    tell(user, { text = locale.gettext("No active RC cars on ground and in range.") })
    return
  end
  local places = {}
  for _, car in ipairs(cars) do
    table.insert(places, { text = car:display_name(1), pos = car:bub_pos() })
  end
  local chosen = gapi.choose_place({ title = locale.gettext("Choose car to control."), places = places })
  local place = chosen and places[chosen].pos
  if not place then
    tell(user, { kind = MsgType.info, text = locale.gettext("Never mind.") })
    return
  end
  tell(user, { kind = MsgType.good, text = locale.gettext("You take control of the RC car.") })
  -- The game reads this tile back as JSON when the player moves the car.
  user:set_value("remote_controlling", string.format("[%d,%d,%d]", place.x, place.y, place.z))
  params.item:activate()
end

---Sends one of three signals. Returns false if it would blow up the sender.
---@param user Character
---@param button integer
---@return boolean
local press_button = function(user, button)
  local signal = JsonFlagId.new("RADIOSIGNAL_" .. button)
  for _, item in ipairs(user:all_items_with_flag(signal, false)) do
    if item:has_flag(flag_radio_activation) and item:has_flag(flag_bomb) then
      local text = locale.gettext(
        "The %s in your inventory would explode on this signal.  Place it down before sending the signal."
      )
      tell(user, { kind = MsgType.warning, text = string.format(text, item:display_name(1)) })
      return false
    end
  end
  tell(user, { text = locale.gettext("Click.") })
  gapi.send_radio_signal(user, signal)
  user:mod_moves(-200)
  return true
end

uses.RADIOCONTROL = {
  ---@param params ItemUseParams
  use = function(params)
    local user, control = params.user, params.item
    local chosen = pick(locale.gettext("What to do with radio control?"), {
      control:is_active() and locale.gettext("Stop controlling RC car") or locale.gettext("Take control of RC car"),
      locale.gettext("Press red button"),
      locale.gettext("Press blue button"),
      locale.gettext("Press green button"),
    })
    if not chosen then return 0 end
    if chosen > 1 then
      if not press_button(user, chosen - 1) then return 0 end
    elseif control:is_active() then
      control:deactivate()
      user:remove_value("remote_controlling")
    else
      take_car(params)
    end
    return charges_to_use(control)
  end,
  ---@param params ItemUseParams
  on_tick = function(params)
    local user, control = params.user, params.item
    if not control:units_sufficient(user) then
      control:deactivate()
      user:remove_value("remote_controlling")
    elseif user:get_value("remote_controlling") == "" then
      control:deactivate()
    end
  end,
}

---Breaks through the security of a locked vehicle. Returns whether the vehicle is open then.
---@param params ItemUseParams
---@param vehicle WrappedVehicle
---@return boolean
local hack = function(params, vehicle)
  local user, remote = params.user, params.item
  if not vehicle:is_locked() or not vehicle:has_security_working() then
    vehicle:set_locked(false)
    return true
  end
  if vehicle:is_alarm_on() then
    tell(user, {
      kind = MsgType.bad,
      text = locale.gettext("This vehicle's security system has locked you out!"),
    })
    return false
  end

  local roll = user:roll_vehicle_hack(false)
  if roll < -20 then
    -- The alarm goes off before the user knows that there is one.
    tell(user, { kind = MsgType.bad, text = locale.gettext("You trigger the alarm!") })
    vehicle:set_alarm_on(true)
  elseif roll >= 20 then
    tell(user, { kind = MsgType.good, text = locale.gettext("You quickly bypass the security system!") })
  else
    local question = user:roll_vehicle_hack(true) < 0
        and locale.gettext(
          "Your computer skill and intelligence are too low to ever bypass this car's security system.  Try anyway?"
        )
      or locale.gettext("Try to hack this car's security system?")
    if not gapi.query_yn(question) then
      -- Looking for a security system takes time and power too.
      user:mod_moves(-100)
      remote.charges = remote.charges - 1
      return false
    end
  end

  user:practice(skill_computer, 10, 99, false)
  local seconds = 1
  if roll < -10 then
    seconds = gapi.rng(4, 8)
    tell(user, {
      kind = MsgType.bad,
      text = locale.gettext("You waste some time, but fail to affect the security system."),
    })
  elseif roll < 0 then
    tell(user, { kind = MsgType.bad, text = locale.gettext("You fail to affect the security system.") })
  elseif roll < 20 then
    seconds = gapi.rng(2, 8)
    tell(user, {
      kind = MsgType.mixed,
      text = locale.gettext("You take some time, but manage to bypass the security system!"),
    })
  end
  user:mod_moves(-100 * seconds)
  remote.charges = remote.charges - seconds
  if roll < 0 then return false end
  vehicle:set_locked(false)
  return true
end

---@return WrappedVehicle?
local choose_vehicle = function()
  local map = gapi.get_map()
  local vehicles, places = {}, {}
  for _, vehicle in ipairs(map:get_vehicles()) do
    local pos = vehicle:pos()
    if map:is_inbounds(pos) and vehicle:power_left() > 0 and vehicle:find_part("REMOTE_CONTROLS") then
      table.insert(vehicles, vehicle)
      table.insert(places, { text = vehicle:name(), pos = pos })
    end
  end
  if #vehicles == 0 then
    gapi.add_msg(MsgType.bad, locale.gettext("No vehicle available."))
    return nil
  end
  local chosen = gapi.choose_place({ title = locale.gettext("Select vehicle to access"), places = places })
  return chosen and vehicles[chosen] or nil
end

---Gives up control and looks at the avatar again.
local let_go = function()
  gapi.set_remote_vehicle(nil)
  gapi.set_view_offset(TripointRelMs.new())
end

---@param vehicle WrappedVehicle
---@param on boolean
local switch_cameras = function(vehicle, on)
  if vehicle:has_part("CAMERA") and vehicle:has_part("CAMERA_CONTROL") then vehicle:set_camera_on(on) end
end

---@param vehicle WrappedVehicle
---@return integer
local stop_controlling = function(vehicle)
  if not vehicle:is_moving() and vehicle:is_running() and not vehicle:is_flying() then vehicle:stop_engines() end
  switch_cameras(vehicle, false)
  let_go()
  return 0
end

---@param params ItemUseParams
---@param vehicle WrappedVehicle
local take_vehicle = function(params, vehicle)
  local you = gapi.get_avatar()
  if you:has_trait(trait_wayfarer) or (you:has_trait(trait_wayfarer_self) and vehicle:type() ~= "none") then
    gapi.add_msg(
      MsgType.info,
      locale.gettext("Despite using a controller, you still refuse to take control of this vehicle.")
    )
    return
  end
  params.item:activate()
  gapi.set_remote_vehicle(vehicle)
  tell(params.user, { kind = MsgType.good, text = locale.gettext("You take control of the vehicle.") })
  if not vehicle:is_running() then vehicle:start_engines() end
  switch_cameras(vehicle, true)
end

uses.REMOTEVEH = {
  ---@param params ItemUseParams
  use = function(params)
    local remote = params.item
    local controlled = remote:is_active() and gapi.get_remote_vehicle() or nil
    local texts = {
      controlled and locale.gettext("Stop controlling the vehicle.") or locale.gettext("Take control of a vehicle."),
      locale.gettext("Execute one vehicle action"),
    }
    if controlled then table.insert(texts, locale.gettext("Examine vehicle")) end
    local chosen = pick(locale.gettext("What to do with remote vehicle control:"), texts)
    if not chosen then return 0 end
    if controlled and chosen == 1 then
      remote:deactivate()
      return stop_controlling(controlled)
    end

    local view = gapi.get_view_offset()
    local vehicle = controlled or choose_vehicle()
    if not vehicle or (not controlled and not hack(params, vehicle)) then return 0 end
    local controls = vehicle:find_part("REMOTE_CONTROLS")

    if chosen == 1 then
      take_vehicle(params, vehicle)
    elseif chosen == 2 then
      if not controlled then
        remote:activate()
        gapi.set_remote_vehicle(vehicle)
      end
      vehicle:use_controls(controls or params.pos)
      if not controlled then
        remote:deactivate()
        let_go()
        return charges_to_use(remote)
      end
    else
      vehicle:examine()
    end
    gapi.set_view_offset(controls and controls - gapi.get_avatar():get_pos_ms() or view)
    return charges_to_use(remote)
  end,
  ---@param params ItemUseParams
  on_tick = function(params)
    local user, remote = params.user, params.item
    if not remote:units_sufficient(user) then
      -- The game turns the remote off by itself.
      tell(user, { kind = MsgType.bad, text = locale.gettext("The remote control's battery goes dead.") })
      let_go()
      return
    end
    local vehicle = gapi.get_remote_vehicle()
    if vehicle and vehicle:power_left() > 0 then return end
    if vehicle then
      tell(user, { kind = MsgType.bad, text = locale.gettext("The vehicle's battery died.") })
    else
      tell(user, { text = locale.gettext("Lost contact with the vehicle.") })
    end
    remote:deactivate()
    let_go()
  end,
}

return uses
