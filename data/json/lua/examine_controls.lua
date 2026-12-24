-- Examine actions of switches, readers, doors, traps and of what only shows a text.

local common = require("lua/examine_common")
local look, tell = common.look, common.tell

local trait_debug_build = MutationBranchId.new("DEBUG_HS")
local trap_unfinished = TrapId.new("tr_unfinished_construction")

-- Traps that are this hard to disarm are left alone.
local impossible_trap = 99
-- An intercom calls someone who is nearer than this.
local intercom_range = 10

local examine = {}

---The card that opens each reader. The others take an industrial one.
local cards = { t_card_science = "id_science", t_card_military = "id_military" }

---Switches all lights in the overmap terrain.
---@param params ExamineParams
examine.toggle_lights = function(params)
  local map = gapi.get_map()
  local flag = map:has_furn_flag_at("L_OFF", params.pos) and "L_OFF" or "L_ON"
  gapi.add_msg(map:get_furn_at(params.pos):obj():examine_message())
  for _, light in ipairs(map:find_furniture_in_omt(params.pos, flag)) do
    map:set_furn_at(light, map:get_furn_at(light):obj().transforms_into:int_id())
  end
end

---@param params ExamineParams
examine.controls_gate = function(params)
  local name = common.ter_name(gapi.get_map(), params.pos)
  if not gapi.query_yn(string.format(locale.gettext("Use the %s?"), name)) then return look(params) end
  gapi.toggle_gate(params.pos)
end

---Removes the turrets that the card tells apart friend from foe for.
---@param user Character
---@param pos TripointBubMs
local remove_turrets = function(user, pos)
  local place = gapi.bub_to_abs(pos):to_omt()
  for _, monster in ipairs(gapi.get_all_monsters()) do
    ---@cast monster Monster
    if
      monster:has_flag(MonsterFlag.ID_CARD_DESPAWN)
      and gapi.bub_to_abs(monster:get_pos_ms()):to_omt() == place
      and monster:attitude_to(user) == Attitude.Hostile
    then
      monster:erase()
    end
  end
end

---@param params ExamineParams
examine.cardreader = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local card = ItypeId.new(cards[common.ter_at(map, pos)] or "id_industrial")
  if user:has_item_with_id(card, false) and gapi.query_yn(locale.gettext("Swipe your ID card?")) then
    user:mod_moves(-1)
    local opened = map:open_locked_doors_near(pos)
    remove_turrets(user, pos)
    if not opened then return gapi.add_msg(locale.gettext("The nearby doors are already opened.")) end
    gapi.add_msg(locale.gettext("You insert your ID card."))
    gapi.add_msg(MsgType.good, locale.gettext("The nearby doors unlock."))
    user:use_amount(card, 1)
  elseif gapi.query_yn(locale.gettext("Attempt to hack this card-reader?")) then
    gapi.start_hacking(user, pos)
  end
end

---@param params ExamineParams
examine.intercom = function(params)
  for _, npc in ipairs(gapi.get_all_npcs()) do
    ---@cast npc Npc
    if
      npc:get_class_id() == "NC_ROBOFAC_INTERCOM"
      and coords.rl_dist(npc:get_pos_ms(), params.pos) < intercom_range
    then
      return npc:talk_to_u()
    end
  end
  if params.user:is_avatar() then gapi.add_msg(MsgType.info, locale.gettext("No one responds.")) end
end

---Refers to "The Enigma of Amigara Fault".
examine.fault = function()
  gapi.popup(
    locale.gettext(
      "This wall is perfectly vertical.  Odd, twisted holes are set in it, leading\nas far back into the solid rock as you can see.  The holes are humanoid in\nshape, but with long, twisted, distended limbs."
    )
  )
end

---Shows the `message` of the furniture, or of the terrain if there is none.
---@param params ExamineParams
examine.notify = function(params)
  local map = gapi.get_map()
  local has_furniture = common.furn_at(map, params.pos) ~= "f_null"
  local text = has_furniture and map:get_furn_at(params.pos):obj():examine_message()
    or map:get_ter_at(params.pos):obj():examine_message()
  if text ~= "" then gapi.popup(text) end
end

---@param params ExamineParams
examine.check_power = function(params)
  local battery = gapi.get_battery_at(params.pos)
  if battery then
    local text = locale.gettext("This battery stores %d out of %d kJ of electric power.")
    gapi.add_msg(MsgType.info, string.format(text, battery.stored, battery.capacity))
  end
  local grid = gapi.get_distribution_grid_tracker():grid_at(gapi.bub_to_abs(params.pos))
  local stored = grid:get_resource(false)
  local text = locale.gettext(
    "This electric grid locally stores %d out of %d kJ, and has connections to %d kJ of electric power."
  )
  local elsewhere = grid:get_resource(true) - stored
  gapi.add_msg(MsgType.info, string.format(text, stored, grid:get_resource_capacity(), elsewhere))
end

---Looks through a door from the inside, or opens it. From the outside it is only a locked door.
---@param params ExamineParams
examine.door_peephole = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  if map:is_outside(user:get_pos_ms()) then
    if map:has_flag_at("OPENCLOSE_INSIDE", pos) then return gapi.call_builtin_examine("locked_object", user, pos) end
    return tell(user, locale.gettext("You cannot look through the peephole from the outside."))
  end
  local door = { pos = pos, user = user, inside = true }
  local choice = 0
  if not map:can_open_door(door) then
    local menu = UiList.new()
    menu:text(locale.gettext("Do what with the door?"))
    common.add_choice(menu, { text = locale.gettext("Peek through peephole.") })
    common.add_choice(menu, { text = locale.gettext("Open door.") })
    choice = menu:query()
  end
  if choice == 0 then
    gapi.peek(pos - user:get_pos_ms())
    tell(user, locale.gettext("You peek through the peephole."))
  elseif choice == 1 then
    map:open_door(door)
    tell(user, locale.gettext("You open the door."))
  else
    tell(user, locale.gettext("Never mind."))
  end
end

---Goes on with an unfinished construction, or takes it down.
---@param params ExamineParams
---@param work { construction: ConstructionId, progress: integer }
local examine_construction = function(params, work)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local built = work.construction:obj()
  local can_build_all = user:has_trait(trait_debug_build)
  if not user:can_see_fine_details() and not built.dark_craftable and not can_build_all then
    return gapi.add_msg(MsgType.info, locale.gettext("It is too dark to construct right now."))
  end
  local text = locale.gettext("Unfinished task: %s, %d%% complete here, continue construction?")
  if gapi.query_yn(string.format(text, built.group:obj():name(), work.progress)) then
    if can_build_all or user:has_construction_skills(work.construction) then
      return user:continue_construction(pos)
    end
    text = locale.gettext("%s can't work on this construction anymore.")
    return gapi.add_msg(MsgType.info, string.format(text, user:disp_name(false, false)))
  end
  if not gapi.query_yn(locale.gettext("Cancel construction?")) then return end
  map:disarm_trap_at(pos)
  for _, component in ipairs(map:take_unfinished_construction_at(pos)) do
    map:add_item(user:get_pos_ms(), component)
  end
end

---@param params ExamineParams
examine.trap = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local id = map:get_trap_at(pos)
  local trap = id:obj()
  if not user:is_avatar() or trap:is_null() then return end
  local work = map:get_unfinished_construction_at(pos)
  if work then return examine_construction(params, work) end
  if id:str_id() == trap_unfinished or not trap:can_see(pos, user) then return end

  local difficulty = trap:get_difficulty()
  if difficulty >= impossible_trap then
    local text = locale.gettext("That %s looks too dangerous to mess with.  Best leave it alone.")
    return gapi.add_msg(MsgType.info, string.format(text, trap:name()))
  end
  -- Some traps, such as a cot, cannot hurt anyone.
  local is_harmless = difficulty == 0 and trap:get_avoidance() == 0
  local question = is_harmless and locale.gettext("There is a %s there.  Take down?")
    or locale.gettext("There is a %s there.  Disarm?")
  if gapi.query_yn(string.format(question, trap:name())) then map:disarm_trap_at(pos) end
end

return examine
