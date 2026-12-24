-- Radios, music players, sensors and other electronics, by the id that items name in `use_action`.

local fill = require("lua/examine_common").fill
local helpers = require("lua/iuse/helpers")
local menus = require("lua/iuse/menus")
local readers = require("lua/iuse/digital_reader")
local charges_to_use, name_of, one_in, tell = helpers.charges_to_use, helpers.name_of, helpers.one_in, helpers.tell

local activity_game = ActivityTypeId.new("ACT_GAME")
local activity_robot_control = ActivityTypeId.new("ACT_ROBOT_CONTROL")
local arm_l = BodyPartTypeId.new("arm_l")
local arm_r = BodyPartTypeId.new("arm_r")
local bionic_shock = BionicDataId.new("bio_shock")
local effect_docile = EffectTypeId.new("docile")
local flag_barometer = JsonFlagId.new("BAROMETER")
local flag_digital_reader = JsonFlagId.new("DIGITAL_READER")
local flag_hygrometer = JsonFlagId.new("HYGROMETER")
local flag_no_unwield = JsonFlagId.new("NO_UNWIELD")
local flag_radioactive = JsonFlagId.new("RADIOACTIVE")
local flag_thermometer = JsonFlagId.new("THERMOMETER")
local flag_weather_forecast = JsonFlagId.new("WEATHER_FORECAST")
local flag_windmeter = JsonFlagId.new("WINDMETER")
local morale_game = MoraleTypeDataId.new("morale_game")
local skill_computer = SkillId.new("computer")
local trait_illiterate = MutationBranchId.new("ILLITERATE")

---How many columns of a broadcast a radio plays in one turn.
local radio_columns_per_turn = 25
---The number that activities use for no position in the inventory.
local no_position = -2147483648

---@param user Character
---@param text string
local warn = function(user, text) tell(user, { text = text, kind = MsgType.info }) end

---@param item Item
---@return string
local id_of = function(item) return item:get_type():str() end

---@param count integer
---@param sides integer
---@return integer
local dice = function(count, sides)
  local sum = 0
  for _ = 1, count do
    sum = sum + gapi.rng(1, math.max(1, sides))
  end
  return sum
end

---Makes a use that turns an item on, if it has power.
---@param opts { on: string, text: fun(): string }
---@return fun(params: ItemUseParams): integer
local turn_on = function(opts)
  return function(params)
    local user, item = params.user, params.item
    if item:units_sufficient(user) then
      tell(user, { text = opts.text() })
      item:convert(ItypeId.new(opts.on))
      item:activate()
    else
      tell(user, { text = locale.gettext("It's dead.") })
    end
    return charges_to_use(item)
  end
end

---@param item Item
---@param off string
local turn_off = function(item, off)
  item:convert(ItypeId.new(off))
  item:deactivate()
end

---The tower that a radio is tuned to, if the avatar receives it.
---@param frequency integer
---@return RadioStation?
local find_station = function(frequency)
  for _, station in ipairs(gapi.get_radio_stations()) do
    if station.frequency == frequency then return station end
  end
  return nil
end

---What a radio plays this turn: a few words, with the letters that static drowns out garbled.
---@param station RadioStation
---@return string
local hear_station = function(station)
  local message = locale.gettext("Radio: Kssssssssssssh.")
  if station.is_broadcast then
    message = station.message
  elseif station.is_weather_radio then
    message = gapi.get_weather_forecast(station.pos)
  end
  local lines = gapi.fold_text(message, radio_columns_per_turn)
  local line = lines[gapi.current_turn():to_turn() % math.max(1, #lines) + 1] or ""
  local heard = gapi.obscure_text(line, function()
    local signal, static = dice(10, station.strength * 3), dice(10, 100)
    if static <= signal then return "keep" end
    return static < signal * 1.1 and one_in(4) and "random" or "#"
  end)
  return string.format(locale.gettext("radio: %s"), heard)
end

---@param params ItemUseParams
local play_radio = function(params)
  local station = find_station(params.item.frequency)
  gapi.sound({
    pos = params.pos,
    volume = "60 dB",
    category = "electronic_speech",
    text = station and hear_station(station) or locale.gettext("Radio: Kssssssssssssh."),
  })
  if gapi.is_sound_channel_playing(SfxChannel.radio) then return end
  if one_in(10) then
    gapi.play_ambient_variant_sound("radio", "static", 100, SfxChannel.radio, 300, -1, 0)
  elseif one_in(10) then
    gapi.play_ambient_variant_sound("radio", "inaudible_chatter", 100, SfxChannel.radio, 300, -1, 0)
  end
end

---Tunes a radio to the next higher frequency that it receives, or from the highest to the lowest.
---@param radio Item
local scan_stations = function(radio)
  local lowest, next_higher = nil, nil
  for _, station in ipairs(gapi.get_radio_stations()) do
    local frequency = station.frequency
    if frequency > radio.frequency then
      next_higher = math.min(next_higher or frequency, frequency)
    elseif frequency < radio.frequency then
      lowest = math.min(lowest or frequency, frequency)
    end
  end
  radio.frequency = next_higher or lowest or radio.frequency
end

---@param params ItemUseParams
---@return integer
local use_running_radio = function(params)
  local user, radio = params.user, params.item
  local choice = 2
  if radio:ammo_remaining() > 0 then
    choice = menus.pick(locale.gettext("Radio:"), { locale.gettext("Scan"), locale.gettext("Turn off") }) or 0
  end
  if choice == 1 then
    scan_stations(radio)
  elseif choice == 2 then
    tell(user, { text = locale.gettext("The radio dies.") })
    turn_off(radio, "radio")
    gapi.stop_sound_channel(SfxChannel.radio)
  end
  return charges_to_use(radio)
end

---The running radio that the user has, or that lies on the same tile.
---@param user Character
---@return Item?
local find_running_radio = function(user)
  ---@param item Item
  local is_running = function(item) return id_of(item) == "radio_on" end
  local carried = user:items_with(is_running)[1]
  if carried then return carried end
  for _, item in ipairs(gapi.get_map():get_items_at(user:bub_pos()):items()) do
    if is_running(item) then return item end
  end
  return nil
end

---@param params ItemUseParams
---@return integer
local use_directional_antenna = function(params)
  local user = params.user
  local radio = find_running_radio(user)
  if not radio then
    gapi.add_msg(MsgType.info, locale.gettext("Must have an active radio to check for signal direction."))
    return 0
  end
  local station = find_station(radio.frequency)
  if not station then
    warn(user, locale.gettext("You can't find the direction if your radio isn't tuned."))
    return 0
  end
  local text = locale.gettext("The signal seems strongest to the %s.")
  gapi.add_msg(string.format(text, gapi.direction_name(station.direction)))
  return charges_to_use(params.item)
end

---@param params ItemUseParams
local make_noise = function(params)
  gapi.sound({
    pos = params.pos,
    volume = "100 dB",
    category = "alarm",
    --~ the sound of a noise emitter when turned on
    text = locale.gettext("KXSHHHHRRCRKLKKK!"),
    id = "tool",
    variant = "noise_emitter",
  })
end

---@param params ItemUseParams
---@return integer
local stop_noise = function(params)
  tell(params.user, { text = locale.gettext("The infernal racket dies as the noise emitter turns off.") })
  turn_off(params.item, "noise_emitter")
  return charges_to_use(params.item)
end

---@param params ItemUseParams
local play_mp3 = function(params)
  local user, player = params.user, params.item
  if not gapi.is_carrying(user, player) then return end
  if player:has_flag(flag_digital_reader) then
    digital_media.initialize(player)
    readers.play_selected_music(user, { reader = player, pos = params.pos, volume = "40 dB" })
  else
    gapi.play_music(user, { pos = params.pos, volume = "40 dB", max_morale = 20 })
  end
end

---@param params ItemUseParams
---@return integer
local stop_mp3 = function(params)
  local user, player = params.user, params.item
  if player:has_flag(flag_digital_reader) then
    digital_media.finish_music(user, player)
    player:erase_var("EIPC_MUSIC_ON")
  end
  -- `mp3_on` turns back into `mp3`, and so on.
  local off = id_of(player):match("^(.*)_[^_]*$") or id_of(player)
  tell(user, { text = string.format(locale.gettext("The %s turns off."), player:display_name(1)) })
  turn_off(player, off)
  user:mod_moves(-200)
  return charges_to_use(player)
end

---What a geiger counter says at up to each level of radiation.
---@param radiation integer
---@return { text: string, kind: MsgType }
local describe_radiation = function(radiation)
  local text = locale.gettext
  if radiation > 50 then return { text = text("The geiger counter buzzes intensely."), kind = MsgType.warning } end
  if radiation > 35 then return { text = text("The geiger counter clicks wildly."), kind = MsgType.warning } end
  if radiation > 25 then return { text = text("The geiger counter clicks rapidly."), kind = MsgType.warning } end
  if radiation > 15 then return { text = text("The geiger counter clicks steadily."), kind = MsgType.warning } end
  if radiation > 8 then return { text = text("The geiger counter clicks slowly."), kind = MsgType.warning } end
  if radiation > 4 then return { text = text("The geiger counter clicks intermittently."), kind = MsgType.neutral } end
  return { text = text("The geiger counter clicks once."), kind = MsgType.neutral }
end

---@param params ItemUseParams
local measure_radiation = function(params)
  local radiation = gapi.get_radiation(params.pos)
  if radiation == 0 then return end
  local text, variant = locale.gettext("clicking"), "geiger_low"
  if radiation > 50 then
    text, variant = locale.gettext("buzzing"), "geiger_high"
  elseif radiation > 25 then
    text, variant = locale.gettext("rapid clicking"), "geiger_medium"
  end
  gapi.sound({ pos = params.pos, volume = "50 dB", category = "alarm", text = text, id = "tool", variant = variant })
  if not params.user:can_hear(params.pos, 50) then return end
  local message = describe_radiation(radiation)
  gapi.add_msg(message.kind, message.text)
end

---@param user Character
---@return boolean
local scan_person = function(user)
  local pos = gapi.choose_adjacent_highlight(
    locale.gettext("Scan whom?"),
    locale.gettext("There is no one to scan nearby."),
    ---@param tile TripointBubMs
    function(tile) return gapi.get_character_at(tile, false) ~= nil end
  )
  if not pos then return false end
  local who = gapi.get_character_at(pos, false)
  if who and who:is_avatar() then
    local text = locale.gettext("Your radiation level: %d mSv (%d mSv from items)")
    warn(user, string.format(text, who:get_rad(), gapi.get_leak_level(who, flag_radioactive)))
  elseif who then
    local text = locale.gettext("%s's radiation level: %d mSv (%d mSv from items)")
    warn(user, string.format(text, who.name, who:get_rad(), gapi.get_leak_level(who, flag_radioactive)))
  end
  return true
end

---@param params ItemUseParams
---@return integer
local use_geiger = function(params)
  local user, counter = params.user, params.item
  if id_of(counter) == "geiger_on" then
    gapi.add_msg(locale.gettext("The geiger counter's SCANNING LED turns off."))
    turn_off(counter, "geiger_off")
    return 0
  end
  local choice = menus.pick(locale.gettext("Geiger counter:"), {
    locale.gettext("Scan yourself or other person"),
    locale.gettext("Scan the ground"),
    locale.gettext("Turn continuous scan on"),
  })
  if not choice or (choice == 1 and not scan_person(user)) then return 0 end
  if choice == 2 then
    local text = locale.gettext("The ground's radiation level: %d mSv/h")
    warn(user, string.format(text, gapi.get_radiation(user:bub_pos())))
  elseif choice == 3 then
    tell(user, { text = locale.gettext("The geiger counter's scan LED turns on.") })
    counter:convert(ItypeId.new("geiger_on"))
    counter:activate()
  end
  user:mod_moves(-100)
  return charges_to_use(counter)
end

---@param cuffs Item
local open_cuffs = function(cuffs)
  cuffs:unset_flag(flag_no_unwield)
  cuffs:deactivate()
end

---Whether the cuffs hold the hands of the user.
---@param user Character
---@param cuffs Item
---@return boolean
local is_cuffed = function(user, cuffs)
  local wielded = user:wielded_items()[1]
  return gapi.is_carrying(user, cuffs) and wielded ~= nil and id_of(wielded) == "e_handcuffs"
end

---Shocks the prisoner, who moved.
---@param user Character
---@param cuffs Item
local shock_prisoner = function(user, cuffs)
  if not is_cuffed(user, cuffs) then
    gapi.add_msg(MsgType.bad, string.format(locale.gettext("The %s spark with electricity!"), name_of(cuffs)))
  elseif not user:is_elec_immune() then
    gapi.add_msg(MsgType.bad, locale.gettext("Ouch, the cuffs shock you!"))
    user:apply_damage(nil, arm_l:int_id(), gapi.rng(0, 2), false)
    user:apply_damage(nil, arm_r:int_id(), gapi.rng(0, 2), false)
    user:mod_pain(gapi.rng(2, 5))
  elseif one_in(10) then
    gapi.add_msg(
      MsgType.good,
      locale.gettext("The cuffs try to shock you, but you're protected from electricity.")
    )
  end
end

---Whether the shock bionic of the user burns out the cuffs.
---@param user Character
---@param cuffs Item
---@return boolean
local shock_cuffs = function(user, cuffs)
  if not gapi.is_carrying(user, cuffs) or not user:has_active_bionic(bionic_shock) then return false end
  local power = bionic_shock:obj().power_trigger
  if user:get_power_level() < power or not one_in(5) then return false end
  user:mod_power_level(Energy.from_joule(-power:to_joule()))
  return true
end

---@param params ItemUseParams
local guard_prisoner = function(params)
  local user, cuffs, pos = params.user, params.item, params.pos
  if gapi.get_map():has_flag_at("SWIMMABLE", pos) then
    cuffs:ammo_unset()
    open_cuffs(cuffs)
    gapi.add_msg(MsgType.good, string.format(locale.gettext("%s automatically turned off!"), name_of(cuffs)))
    return
  end
  if cuffs.charges == 0 then
    gapi.sound({
      pos = user:bub_pos(),
      volume = "40 dB",
      category = "combat",
      text = "Click.",
      id = "tool",
      variant = "handcuffs",
    })
    open_cuffs(cuffs)
    if is_cuffed(user, cuffs) then
      gapi.add_msg(MsgType.good, string.format(locale.gettext("%s on your hands opened!"), name_of(cuffs)))
    end
    return
  end
  if shock_cuffs(user, cuffs) then
    cuffs:ammo_unset()
    open_cuffs(cuffs)
    local text = locale.gettext("The %s crackle with electricity from your bionic, then come off your hands!")
    gapi.add_msg(MsgType.good, string.format(text, name_of(cuffs)))
    return
  end
  if gapi.once_every(TimeDuration.from_minutes(1)) then
    gapi.sound({
      pos = user:bub_pos(),
      volume = "70 dB",
      category = "alarm",
      text = locale.gettext("a police siren, whoop WHOOP."),
      id = "environment",
      variant = "police_siren",
    })
  end
  local has_moved = cuffs:get_var_num("HANDCUFFS_X", 0) ~= pos.x or cuffs:get_var_num("HANDCUFFS_Y", 0) ~= pos.y
  if has_moved and cuffs:ammo_remaining() > cuffs:get_type():obj():maximum_charges() - 1000 then
    shock_prisoner(user, cuffs)
    cuffs.charges = math.max(1, cuffs.charges - 50)
    cuffs:set_var_str("HANDCUFFS_X", tostring(pos.x))
    cuffs:set_var_str("HANDCUFFS_Y", tostring(pos.y))
  end
end

---@param params ItemUseParams
---@return integer
local use_cuffs = function(params)
  local cuffs = params.item
  local text = cuffs:is_active()
      and locale.gettext("The %s are clamped tightly on your wrists.  You can't take them off.")
    or locale.gettext("The %s have discharged and can be taken off.")
  gapi.add_msg(string.format(text, name_of(cuffs)))
  return charges_to_use(cuffs)
end

---@param params ItemUseParams
local speak_as_foodperson = function(params)
  if not gapi.once_every(TimeDuration.from_minutes(1)) then return end
  local speech = gapi.get_speech("foodperson_mask")
  gapi.sound({
    pos = params.pos,
    volume = speech.volume .. " dB",
    category = "alarm",
    text = speech.text,
    id = "speech",
    variant = "foodperson_mask",
  })
end

---@param params ItemUseParams
---@return integer
local show_shift = function(params)
  local left = gapi.get_time_left(params.item) or TimeDuration.from_turns(0)
  warn(params.user, string.format(locale.gettext('Your HUD lights-up: "Your shift ends in %s".'), tostring(left)))
  return 0
end

---Shows a reading. A device that measures nothing else says its own name.
---@param params ItemUseParams
---@param opts { only: string, text: string, value: string }
local show_reading = function(params, opts)
  local item = params.item
  local text = id_of(item) == opts.only
      and fill(locale.gettext("The %1$s reads %2$s."), name_of(item), opts.value)
    or string.format(opts.text, opts.value)
  tell(params.user, { text = text })
end

---@param params ItemUseParams
---@return integer
local read_weather = function(params)
  local user, item = params.user, params.item
  local readings = gapi.get_weather_readings(user)
  if id_of(item) == "weather_reader" then
    local text = locale.gettext("The %s's monitor slowly outputs the data…")
    tell(user, { text = string.format(text, name_of(item)) })
  end
  if item:has_flag(flag_thermometer) then
    show_reading(params, {
      only = "thermometer",
      text = locale.gettext("Temperature: %s."),
      value = readings.temperature,
    })
    if readings.water_temperature then
      local text = locale.gettext("Water temperature: %s.")
      tell(user, { text = string.format(text, readings.water_temperature) })
    end
  end
  if item:has_flag(flag_hygrometer) then
    show_reading(params, {
      only = "hygrometer",
      text = locale.gettext("Relative Humidity: %s."),
      value = readings.humidity,
    })
  end
  if item:has_flag(flag_barometer) then
    show_reading(params, { only = "barometer", text = locale.gettext("Pressure: %s."), value = readings.pressure })
  end
  local station = item:has_flag(flag_weather_forecast) and find_station(item.frequency)
  if station then
    local text = locale.gettext("Automatic weather report %s")
    tell(user, { text = string.format(text, gapi.get_weather_forecast(station.pos)) })
  end
  if item:has_flag(flag_windmeter) then
    -- The first place of the text has no number, which `fill` needs.
    local format = locale.gettext("Wind: %.1f %2$s from the %3$s.\nFeels like: %4$s."):gsub("%%%.1f", "%%1$.1f")
    tell(user, {
      text = fill(format, readings.wind, readings.wind_unit, readings.wind_direction, readings.feels_like),
    })
  end
  return 0
end

---@param params ItemUseParams
---@return integer
local play_portable_game = function(params)
  local user, console = params.user, params.item
  if user:is_npc() then return 0 end
  if user:is_mounted() then
    warn(user, locale.gettext("You cannot do that while mounted."))
    return 0
  end
  if user:is_underwater() then
    warn(user, locale.gettext("You can't do that while underwater."))
    return 0
  end
  if user:has_trait(trait_illiterate) then
    warn(user, locale.gettext("You're illiterate!"))
    return 0
  end
  if not console:units_sufficient(user, console:ammo_required() * 15) then
    warn(user, locale.gettext("You don't have enough charges to play."))
    return 0
  end
  local games = {
    "robot_finds_kitten",
    "snake_game",
    "sokoban_game",
    "minesweeper_game",
    "lightson_game",
    -- Passes the time without a game to play.
    "null",
  }
  local game = games[menus.pick(locale.gettext("What do you want to play?"), {
    locale.gettext("Robot finds Kitten"),
    locale.gettext("S N A K E"),
    locale.gettext("Sokoban"),
    locale.gettext("Minesweeper"),
    locale.gettext("Lights on!"),
    locale.gettext("Play anything for a while"),
  }) or 0]
  if not game then return 0 end

  tell(user, { text = string.format(locale.gettext("You play on your %s for a while."), name_of(console)) })
  user:assign_lua_activity({
    type = activity_game,
    duration = TimeDuration.from_minutes(15),
    name = "gaming",
    targets = { console },
  })
  local result = gapi.play_videogame(game)
  if result.message ~= "" then tell(user, { text = result.message }) end
  if result.score ~= 0 then
    user:add_morale(
      morale_game,
      result.score,
      20,
      TimeDuration.from_hours(3),
      TimeDuration.from_minutes(30),
      true,
      nil
    )
  end
  return 0
end

---@param test fun(monster: Monster): boolean
---@return Monster[]
local robots_with = function(test)
  local robots = {}
  for _, monster in ipairs(gapi.get_all_monsters()) do
    if monster:has_flag(MonsterFlag.ELECTRONIC) and test(monster) then table.insert(robots, monster) end
  end
  return robots
end

---Starts to make a robot in range an ally.
---@param user Character
local override_robot = function(user)
  local here = user:bub_pos()
  local robots = robots_with(
    function(monster) return monster.friendly == 0 and assert(here:rl_dist(monster:bub_pos())) <= 10 end
  )
  if #robots == 0 then
    warn(user, locale.gettext("No enemy robots in range."))
    return
  end
  local places = {}
  for _, robot in ipairs(robots) do
    -- The view stays on the user for robots that the user does not see.
    table.insert(places, { text = robot:name(1), pos = user:sees(robot) and robot:bub_pos() or here })
  end
  local robot =
    robots[gapi.choose_place({ title = locale.gettext("Choose an endpoint to hack."), places = places }) or 0]
  if not robot then
    warn(user, locale.gettext("Never mind"))
    return
  end
  local name = robot:name(1)
  if gapi.roll_robot_override(user, { robot = robot, best = true }) < -2 then
    local text =
      locale.gettext("Your computer skill and intelligence are too low to ever override the %s.  Try anyway?")
    if not gapi.query_yn(string.format(text, name)) then
      warn(user, locale.gettext("Never mind"))
      return
    end
  end
  tell(user, { text = string.format(locale.gettext("You start reprogramming the %s into an ally."), name) })
  -- Intelligence and computer skill speed up the preparation.
  local moves = math.max(100, 1000 - user.int_cur * 10 - user:get_skill_level(skill_computer) * 10)
  user:assign_activity(activity_robot_control, moves, -1, no_position, "")
  gapi.set_activity_monsters(user, { robot })
end

---Gives an order to all robots that follow the user. Returns whether there are any.
---@param user Character
---@param opts { text: string, order: fun(robot: Monster) }
---@return boolean
local command_robots = function(user, opts)
  user:mod_moves(-100)
  local robots = robots_with(function(monster) return monster.friendly ~= 0 end)
  for _, robot in ipairs(robots) do
    tell(user, { text = string.format(opts.text, robot:name(1)) })
    opts.order(robot)
  end
  if #robots == 0 then tell(user, { text = locale.gettext("You are not commanding any robots.") }) end
  return #robots > 0
end

---@param params ItemUseParams
---@return integer
local control_robots = function(params)
  local user, item = params.user, params.item
  if not item:units_sufficient(user) then
    tell(user, { text = string.format(locale.gettext("The %s's batteries are dead."), name_of(item)) })
    return 0
  end
  if not readers.can_read_screen(user) then return 0 end
  local choice = menus.pick(locale.gettext("Welcome to hackPRO!:"), {
    locale.gettext("Prepare IFF protocol override"),
    locale.gettext("Set friendly robots to passive mode"),
    locale.gettext("Set friendly robots to combat mode"),
  })
  if not choice then return 0 end
  if choice == 1 then
    override_robot(user)
    return charges_to_use(item)
  end
  local is_done = false
  if choice == 2 then
    is_done = command_robots(user, {
      text = locale.gettext("A following %s goes into passive mode."),
      order = function(robot) robot:add_effect(effect_docile, TimeDuration.from_turns(1)) end,
    })
  else
    is_done = command_robots(user, {
      text = locale.gettext("A following %s goes into combat mode."),
      order = function(robot) robot:remove_effect(effect_docile) end,
    })
  end
  return is_done and charges_to_use(item) or 0
end

---@param params ItemUseParams
---@return integer
local take_apart = function(params)
  local user, item = params.user, params.item
  if not user:is_avatar() then
    gdebug.debugmsg("disassemble iuse is not implemented for NPCs.")
  elseif user:is_mounted() then
    warn(user, locale.gettext("You cannot do that while mounted."))
  elseif gapi.is_carrying(user, item) then
    gapi.disassemble(item)
  end
  return 0
end

---@type table<string, IuseFunctionTable | fun(params: ItemUseParams): integer>
local uses = {
  DIRECTIONAL_ANTENNA = use_directional_antenna,
  DISASSEMBLE = take_apart,
  EHANDCUFFS = { use = use_cuffs, on_tick = guard_prisoner },
  FOODPERSON = { use = show_shift, on_tick = speak_as_foodperson },
  GEIGER = { use = use_geiger, on_tick = measure_radiation },
  MP3_ON = { use = stop_mp3, on_tick = play_mp3 },
  NOISE_EMITTER_OFF = turn_on({
    on = "noise_emitter_on",
    text = function() return locale.gettext("You turn the noise emitter on.") end,
  }),
  NOISE_EMITTER_ON = { use = stop_noise, on_tick = make_noise },
  PORTABLE_GAME = play_portable_game,
  RADIO_OFF = turn_on({ on = "radio_on", text = function() return locale.gettext("You turn the radio on.") end }),
  RADIO_ON = { use = use_running_radio, on_tick = play_radio },
  ROBOTCONTROL = control_robots,
  WEATHER_TOOL = read_weather,
}

return { uses = uses }
