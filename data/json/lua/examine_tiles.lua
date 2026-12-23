-- Examine actions of flowers, barriers, signs and card readers, by the name that terrain and furniture give in
-- `examine_action`.

local common = require("lua/examine_common")
local season_winter, one_in = common.season_winter, common.one_in
local ter_at, set_furn, set_ter = common.ter_at, common.set_furn, common.set_ter
local furn_name, look, tell, harvest = common.furn_name, common.look, common.tell, common.harvest

local trait_arachnid_arms = MutationBranchId.new("ARACHNID_ARMS_OK")
local trait_insect_arms = MutationBranchId.new("INSECT_ARMS_OK")
local trait_bad_knees = MutationBranchId.new("BADKNEES")
local trait_burrow = MutationBranchId.new("BURROW")
local trait_proboscis = MutationBranchId.new("PROBOSCIS")
local trait_beak = MutationBranchId.new("BEAK_HUM")
local trait_illiterate = MutationBranchId.new("ILLITERATE")
local body_null = BodyPartTypeId.NULL_ID()
local body_torso = BodyPartTypeId.new("torso")
local body_mouth = BodyPartTypeId.new("mouth")
local leg_l = BodyPartTypeId.new("leg_l")
local leg_r = BodyPartTypeId.new("leg_r")
local quality_dig = QualityId.new("DIG")
local flag_write_message = JsonFlagId.new("WRITE_MESSAGE")
local item_nectar = ItypeId.new("nectar")

local examine = {}

---Whether a tent stands whole around its center.
---@param map Map
---@param center TripointBubMs
---@param tent table What `ItypeRaw:get_tent` gives.
---@return boolean
local tent_is_whole = function(map, center, tent)
  for _, tile in ipairs(map:points_in_radius(center, tent.radius)) do
    local furn = map:get_furn_at(tile):str_id()
    local distance = coords.square_dist(tile, center)
    if distance == 0 and tent.center then
      if furn ~= tent.center then return false end
    elseif distance < tent.radius then
      if furn ~= tent.floor then return false end
    elseif furn ~= tent.wall and furn ~= tent.door_opened and furn ~= tent.door_closed then
      return false
    end
  end
  return true
end

---Takes down a tent.
---@param params ExamineParams
examine.portable_structure = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local furn = map:get_furn_at(pos)
  local item = furn:obj().deployed_item
  if item:is_null() then
    local text = "unknown furniture %s: don't know how to transform it into an item"
    return gdebug.debugmsg(string.format(text, furn:str_id():str()))
  end
  local name = item:obj():get_name(1)
  local radius = math.max(1, furn:obj():collapse_radius())
  local tent = item:is_valid() and item:obj():get_tent()
  if tent and (tent.center or tent.floor) == furn:str_id() then
    radius = tent.radius
    if not tent_is_whole(map, pos, tent) then
      if not tent.broken then
        gapi.add_msg(string.format(locale.gettext("The %s is broken and can not be picked up."), name))
        return look(params)
      end
      item = tent.broken
      name = string.format(locale.gettext("damaged %s"), name)
    end
  end
  if not gapi.query_yn(string.format(locale.gettext("Take down the %s?"), name)) then return look(params) end
  user:mod_moves(-2)
  for _, tile in ipairs(map:points_in_radius(pos, radius)) do
    set_furn(map, tile, "f_null")
  end
  map:add_item(pos, gapi.create_item(item, -1))
end

---Climbs over an obstacle. Returns false if the user slips and stays where they are.
---@param user Character
---@param low boolean
---@return boolean
local climb = function(user, low)
  local agile = user:mutation_value("movecost_obstacle_modifier") <= 0.5
  local bare_torso = not user:wearing_something_on(body_torso:int_id())
  if low then
    gapi.add_msg(
      agile and locale.gettext("You vault over the obstacle with ease.") or locale.gettext("You vault over the obstacle.")
    )
    user:mod_moves(agile and -100 or -300)
  elseif user:has_trait(trait_arachnid_arms) and bare_torso then
    gapi.add_msg(locale.gettext("Climbing this obstacle is trivial for one such as you."))
    user:mod_moves(-75)
  elseif user:has_trait(trait_insect_arms) and bare_torso then
    gapi.add_msg(locale.gettext("You quickly scale the fence."))
    user:mod_moves(-90)
  elseif agile then
    gapi.add_msg(locale.gettext("This obstacle is no match for your freerunning abilities."))
    user:mod_moves(-100)
  else
    user:mod_moves(-400)
    if gapi.slip_down() then return false end
    local dexterity = user.dex_cur
    if user:has_trait(trait_bad_knees) then dexterity = dexterity // 2 end
    user:mod_moves(dexterity * 10)
    local volume = gapi.get_heard_volume(gapi.get_avatar():get_pos_ms(), 60)
    gapi.play_variant_sound("plmove", "clear_obstacle", volume, true)
  end
  return true
end

---@param params ExamineParams
examine.chainfence = function(params)
  local user, pos = params.user, params.pos
  if user:get_pos_ms() == pos or not gapi.query_yn(locale.gettext("Climb obstacle?")) then return look(params) end
  local map = gapi.get_map()
  if not climb(user, map:has_flag_at("CLIMB_SIMPLE", pos)) then return end
  if user.in_vehicle then map:unboard_vehicle_at(user:get_pos_ms()) end
  user:set_pos_ms(pos)
end

---@param params ExamineParams
examine.curtains = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local curtained = map:has_flag_at("BARRICADABLE_WINDOW_CURTAINS", pos)
  if map:is_outside(user:get_pos_ms()) and (map:has_flag_at("WALL", pos) or curtained) then
    return gapi.call_builtin_examine("locked_object", user, pos)
  end
  local terrain = map:get_ter_at(pos):obj()
  local menu = UiList.new()
  menu:text(locale.gettext("Do what with the curtains?"))
  menu:add(0, locale.gettext("Peek through the closed curtains."))
  menu.entries[1].enable = curtained and terrain.close:is_null()
  menu.entries[1]:set_hotkey("p")
  menu:add(1, locale.gettext("Tear down the curtains."))
  menu.entries[2]:set_hotkey("t")
  local choice = menu:query()
  if choice == 0 then
    gapi.peek(pos - user:get_pos_ms())
    tell(user, locale.gettext("You carefully peek through the curtains."))
  elseif choice == 1 then
    local bare = terrain:curtain_transform()
    if bare then map:set_ter_at(pos, bare:int_id()) end
    local here = user:get_pos_ms()
    map:spawn_items({ pos = here, item = ItypeId.new("nail"), count = 1, charges = 4 })
    map:spawn_items({ pos = here, item = ItypeId.new("sheet"), count = 2 })
    map:spawn_items({ pos = here, item = ItypeId.new("stick"), count = 1 })
    map:spawn_items({ pos = here, item = ItypeId.new("string_36"), count = 1 })
    user:mod_moves(-1000)
    tell(user, locale.gettext("You tear the curtains and curtain rod off the windowframe."))
  else
    tell(user, locale.gettext("Never mind."))
  end
end

---@param params ExamineParams
examine.sign = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local old_text = map:get_signage_at(pos)
  local written = old_text ~= ""
  if user:has_trait(trait_illiterate) then
    gapi.popup(locale.gettext("You're illiterate, and can't read the message on the sign."))
  elseif written then
    gapi.popup(old_text)
  else
    tell(user, locale.gettext("Nothing legible on the sign."))
  end

  local pens = user:crafting_inventory():items_with(
    function(item) return item:has_flag(flag_write_message) and item.charges > 0 end
  )
  if #pens == 0 then return end
  local question = written and locale.gettext("Overwrite the existing message on the sign?")
    or locale.gettext("Add a message to the sign?")
  local text = ""
  if gapi.query_yn(question) then
    local input = PopupInputStr.new()
    input:title(locale.gettext("Write what?"))
    input:identifier("signage")
    text = input:query_str()
  end
  if text == "" then return tell(user, locale.gettext("You leave the sign alone.")) end
  map:set_signage_at(pos, text)
  if user:is_avatar() then
    gapi.add_msg(
      MsgType.info,
      written and locale.gettext("You overwrite the previous message on the sign with your graffiti.")
        or locale.gettext("You graffiti a message onto the sign.")
    )
  end
  user:mod_moves(-20 * #text)
  local types = {}
  for _, pen in ipairs(pens) do
    table.insert(types, pen:get_type())
  end
  user:use_any_tool(types, 1)
end

---Uses up one card of this type if the user has one and agrees to swipe it.
---@param user Character
---@param id string
---@return boolean
local swipe_card = function(user, id)
  local card = ItypeId.new(id)
  if not user:has_item_with_id(card, false) or not gapi.query_yn(locale.gettext("Swipe your ID card?")) then
    return false
  end
  user:mod_moves(-100)
  user:use_amount(card, 1)
  return true
end

---@param params ExamineParams
examine.cardreader_robofac = function(params)
  local user, pos = params.user, params.pos
  if not swipe_card(user, "id_science") then
    gapi.add_msg(
      locale.gettext("You have never seen this card reader model before.  Hacking it seems impossible.")
    )
    return
  end
  gapi.add_msg(MsgType.bad, locale.gettext("The card reader short circuits!"))
  set_ter(gapi.get_map(), pos, "t_card_reader_broken")
  gapi.call_builtin_examine("intercom", user, pos)
end

---@param params ExamineParams
examine.cardreader_plutgen = function(params)
  local pos = params.pos
  if not swipe_card(params.user, "id_military") then
    gapi.add_msg(
      locale.gettext(
        "The plutonium generator has significant security measures in place. Without the necessary ID, you'll have to remove it by hand."
      )
    )
    return
  end
  gapi.add_msg(locale.gettext("You insert your ID card."))
  gapi.add_msg(
    MsgType.good,
    locale.gettext(
      "The plutonium generator beeps twice, then disengages from the surrounding conduits with a series of mechanical clunks."
    )
  )
  local map = gapi.get_map()
  set_ter(map, pos, "t_concrete")
  map:add_item(pos, gapi.create_item(ItypeId.new("plut_generator_item"), -1))
end

---@param pos TripointBubMs
---@param text string
local reader_says = function(pos, text)
  gapi.sound({
    pos = pos,
    volume = 50,
    category = "electronic_speech",
    text = text,
    id = "speech",
    variant = "welcome",
  })
end

---@param user Character
---@param pos TripointBubMs
local press_mask = function(user, pos)
  user:mod_moves(-100)
  local map = gapi.get_map()
  local doors = map:points_in_radius(pos, 3)
  local opened = false
  for _, tile in ipairs(doors) do
    if ter_at(map, tile) == "t_door_metal_locked" then
      set_ter(map, tile, "t_door_metal_c")
      opened = true
    end
  end
  if opened then
    gapi.add_msg(locale.gettext("You press your face on the reader."))
    gapi.add_msg(MsgType.good, locale.gettext("The nearby doors are unlocked."))
    return reader_says(pos, locale.gettext('"Hello Foodperson.  Welcome home."'))
  end
  gapi.add_msg(locale.gettext("The nearby doors are already unlocked."))
  if not gapi.query_yn(locale.gettext("Lock doors?")) then return end
  for _, tile in ipairs(doors) do
    local door = ter_at(map, tile)
    if door == "t_door_metal_o" or door == "t_door_metal_c" then
      if user:get_pos_ms() ~= tile then
        set_ter(map, tile, "t_door_metal_locked")
      elseif user:is_avatar() then
        gapi.add_msg(MsgType.bad, locale.gettext("You are in the way of the door, move before trying again."))
      end
    end
  end
end

---@param params ExamineParams
examine.cardreader_fp = function(params)
  local user, pos = params.user, params.pos
  local worn, owned = false, false
  for _, id in ipairs({ ItypeId.new("foodperson_mask"), ItypeId.new("foodperson_mask_on") }) do
    worn = worn or user:worn_with_id(id, body_null:int_id())
    owned = owned or user:has_item_with_id(id, false)
  end
  if worn and gapi.query_yn(locale.gettext("Press mask on the reader?")) then return press_mask(user, pos) end
  if owned then
    return reader_says(pos, locale.gettext('"FOODPERSON DETECTED.  Please make yourself presentable."'))
  end
  reader_says(pos, locale.gettext('"Your face is inadequate.  Please go away."'))
  if gapi.query_yn(locale.gettext("Attempt to hack this card-reader?")) then gapi.start_hacking(user, pos) end
end

---Whether it is winter, after telling that the flower is dead.
---@param params ExamineParams
---@return boolean
local is_dead = function(params)
  if gapi.current_turn():season_index() ~= season_winter then return false end
  gapi.add_msg(MsgType.info, locale.gettext("This flower is dead.  You can't get it."))
  look(params)
  return true
end

---Whether the user can drink nectar and is hungry enough for it.
---@param user Character
---@param nectar Item
---@return boolean
local can_drink = function(user, nectar)
  return (user:has_active_mutation(trait_proboscis) or user:has_active_mutation(trait_beak))
    and user:max_stored_kcal() - user:get_stored_kcal() > nectar:get_kcal()
    and not user:wearing_something_on(body_mouth:int_id())
end

---Asks whether to pick the flower on a tile.
---@param map Map
---@param params ExamineParams
---@param text string
---@return boolean
local agrees_to_pick = function(map, params, text)
  if gapi.query_yn(string.format(text, furn_name(map, params.pos))) then return true end
  look(params)
  return false
end

---@param params ExamineParams
examine.flower_poppy = function(params)
  if is_dead(params) then return end
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local nectar = gapi.create_item(item_nectar, 1)
  if can_drink(user, nectar) then
    local text = locale.gettext("You feel woozy as you explore the %s. Drink?")
    if not gapi.query_yn(string.format(text, furn_name(map, pos))) then return end
    user:mod_moves(-3000)
    gapi.add_msg(locale.gettext("You slowly suck up the nectar."))
    user:eat(nectar)
    user:mod_fatigue(20)
    user:add_effect(EffectTypeId.new("pkill2"), TimeDuration.from_minutes(7))
    if one_in(20) then user:add_addiction("opiate", 1) end
  end
  if not agrees_to_pick(map, params, locale.gettext("Pick %s?")) then return end

  local resist = user:get_env_resist(body_mouth:int_id())
  if resist < 10 then gapi.add_msg(MsgType.warning, locale.gettext("This flower has a heady aroma.")) end
  -- Rain keeps the scent down.
  local rainy = gapi.get_recent_rain(user:get_pos_ms(), TimeDuration.from_minutes(10)) > 1
  if one_in(rainy and 6 or 3) and resist < 5 then
    gapi.add_msg(MsgType.bad, locale.gettext("You fall asleep…"))
    user:fall_asleep(TimeDuration.from_hours(2))
    gapi.add_msg(MsgType.bad, locale.gettext("Your legs are covered in the poppy's roots!"))
    user:apply_damage(nil, leg_l:int_id(), 4, false)
    user:apply_damage(nil, leg_r:int_id(), 4, false)
    user:mod_moves(-50)
  end
  set_furn(map, pos, "f_null")
  harvest(user, "poppy_bud", false)
  harvest(user, "withered", false)
end

---@param params ExamineParams
examine.flower_dahlia = function(params)
  if is_dead(params) then return end
  local user = params.user
  local nectar = gapi.create_item(item_nectar, 1)
  if can_drink(user, nectar) then
    user:mod_moves(-3000)
    gapi.add_msg(locale.gettext("You drink some nectar."))
    user:eat(nectar)
    return
  end
  local map = gapi.get_map()
  local can_dig = user:has_quality(quality_dig) or user:has_trait(trait_burrow)
  local text = can_dig and locale.gettext("Pick %s?")
    or locale.gettext("You don't have a digging tool to dig up roots.  Pick %s anyway?")
  if not agrees_to_pick(map, params, text) then return end
  set_furn(map, params.pos, "f_null")
  if can_dig then harvest(user, "dahlia_root", false) end
  harvest(user, "seed_dahlia", false)
  harvest(user, "withered", false)
end

---@param params ExamineParams
examine.flower_marloss = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  if gapi.current_turn():season_index() == season_winter then
    gapi.add_msg(MsgType.info, locale.gettext("This flower is still alive, despite the harsh conditions…"))
  end
  if can_drink(user, gapi.create_item(item_nectar, -1)) then
    local text = locale.gettext("You feel out of place as you explore the %s. Drink?")
    if not gapi.query_yn(string.format(text, furn_name(map, pos))) then return end
    user:mod_moves(-3000)
    gapi.add_msg(MsgType.bad, locale.gettext("This flower tastes very wrong…"))
    -- Who can drink from flowers has crossed a threshold of their own, and the Mycus does not want them.
    user:add_effect(EffectTypeId.new("teleglow"), TimeDuration.from_minutes(10))
  end
  if not agrees_to_pick(map, params, locale.gettext("Pick %s?")) then return end
  set_furn(map, pos, "f_null")
  map:spawn_items({ pos = user:get_pos_ms(), item = ItypeId.new("marloss_seed"), count = 1, charges = 3 })
  harvest(user, "withered", false)
end

---@param params ExamineParams
examine.harvested_plant = function(params)
  if params.user:is_avatar() then
    gapi.add_msg(MsgType.info, locale.gettext("Nothing can be harvested from this currently."))
  end
  look(params)
end

---@param params ExamineParams
examine.open_safe = function(params)
  gapi.add_msg(MsgType.info, locale.gettext("You open the unlocked safe."))
  set_furn(gapi.get_map(), params.pos, "f_safe_o")
end

return examine
