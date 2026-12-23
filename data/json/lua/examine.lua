-- Examine actions, by the name that terrain and furniture give in `examine_action`.

local trait_amorphous = MutationBranchId.new("AMORPHOUS")
local skill_fabrication = SkillId.new("fabrication")
local body_torso = BodyPartTypeId.new("torso")
local body_head = BodyPartTypeId.new("head")
local body_foot_l = BodyPartTypeId.new("foot_l")
local body_foot_r = BodyPartTypeId.new("foot_r")
local arm_l = BodyPartTypeId.new("arm_l")
local arm_r = BodyPartTypeId.new("arm_r")
local item_2x4 = ItypeId.new("2x4")
local item_eye = ItypeId.new("petrified_eye")
local flag_forage_poison = JsonFlagId.new("FORAGE_POISON")
local flag_forage_hallu = JsonFlagId.new("FORAGE_HALLU")
local flag_hidden_poison = JsonFlagId.new("HIDDEN_POISON")
local flag_hidden_hallu = JsonFlagId.new("HIDDEN_HALLU")

local season_winter = 3

local one_in = function(chance) return gapi.rng(0, chance - 1) == 0 end

---@param map Map
---@param pos TripointBubMs
---@return string
local furn_at = function(map, pos) return map:get_furn_at(pos):str_id():str() end

---@param map Map
---@param pos TripointBubMs
---@return string
local ter_at = function(map, pos) return map:get_ter_at(pos):str_id():str() end

---@param map Map
---@param pos TripointBubMs
---@param id string
local set_furn = function(map, pos, id) map:set_furn_at(pos, FurnId.new(id):int_id()) end

---@param map Map
---@param pos TripointBubMs
---@param id string
local set_ter = function(map, pos, id) map:set_ter_at(pos, TerId.new(id):int_id()) end

---@param map Map
---@param pos TripointBubMs
---@return string
local ter_name = function(map, pos) return map:get_ter_at(pos):obj():name() end

---Says what is there, as a tile without an examine action does.
---@param params ExamineParams
local look = function(params)
  local map = gapi.get_map()
  local name = furn_at(map, params.pos) ~= "f_null" and map:get_furn_at(params.pos):obj():name()
    or ter_name(map, params.pos)
  gapi.add_msg(string.format(locale.gettext("That is a %s."), name))
end

---Shows a message only if the user is the avatar.
---@param user Character
---@param text string
local tell = function(user, text)
  if user:is_avatar() then gapi.add_msg(text) end
end

-- Kilns and arc furnaces turn what lies in them into something else over some hours.
-- These are functions so that the texts follow a change of the language.
local kiln = function()
  return {
    full_of = { f_kiln_empty = "f_kiln_full", f_kiln_metal_empty = "f_kiln_metal_full" },
    materials = { MaterialTypeId.new("wood"), MaterialTypeId.new("bone"), MaterialTypeId.new("bone_heavy") },
    product = ItypeId.new("charcoal"),
    unfinished = ItypeId.new("unfinished_charcoal"),
    fire = ItypeId.new("fire"),
    charges = 1,
    duration = TimeDuration.from_hours(6),
    has_product = {
      locale.gettext("This kiln already contains charcoal."),
      locale.gettext("Remove it before firing the kiln again."),
    },
    wrong_item = locale.gettext("This kiln contains %s, which can't be made into charcoal!"),
    no_material = locale.gettext("This kiln is empty.  Fill it with wood or bone and try again."),
    too_small = locale.gettext("The batch in this kiln is too small to yield any charcoal."),
    no_fire = locale.gettext("This kiln is ready to be fired, but you have no fire source."),
    ready = locale.gettext("This kiln contains %s %s of material, and is ready to be fired."),
    confirm = locale.gettext("Fire the kiln?"),
    started = locale.gettext("You fire the charcoal kiln."),
    empty = locale.gettext("This kiln is empty…"),
    there = locale.gettext("There's a charcoal kiln there."),
    finished = locale.gettext("It has finished burning, yielding %d charcoal."),
  }
end

local arcfurnace = function()
  return {
    full_of = { f_arcfurnace_empty = "f_arcfurnace_full" },
    materials = { MaterialTypeId.new("cac2powder") },
    product = ItypeId.new("chem_carbide"),
    unfinished = ItypeId.new("unfinished_cac2"),
    fire = ItypeId.new("UPS"),
    charges = 1250,
    duration = TimeDuration.from_hours(2),
    has_product = {
      locale.gettext("This furnace already contains calcium carbide."),
      locale.gettext("Remove it before activating the arc furnace again."),
    },
    wrong_item = locale.gettext("This furnace contains %s, which can't be made into calcium carbide!"),
    no_material = locale.gettext("This furance is empty.  Fill it with powdered coke and lime mix, and try again."),
    too_small = locale.gettext("The batch in this furance is too small to yield usable calcium carbide."),
    no_fire = locale.gettext("This furnace is ready to be turned on, but you lack a UPS with sufficient power."),
    ready = locale.gettext("This furnace contains %s %s of material, and is ready to be turned on."),
    confirm = locale.gettext("Turn on the furnace?"),
    started = locale.gettext("You turn on the furnace."),
    empty = locale.gettext("This furnace is empty…"),
    there = locale.gettext("There's an arc furnace there."),
    finished = locale.gettext("It has finished burning, yielding %d calcium carbide."),
  }
end

---@param item Item
---@param materials MaterialTypeId[]
local made_of_any = function(item, materials)
  for _, material in ipairs(materials) do
    if item:is_made_of(material) then return true end
  end
  return false
end

---Puts a batch of `id` that fills `volume` milliliters at `pos`, even on a tile that takes no items.
---@param pos TripointBubMs
---@param id ItypeId
---@param charges integer
local put_batch = function(pos, id, charges)
  local batch = gapi.create_item(id, -1)
  batch.charges = charges
  gapi.get_map():add_item_unchecked(pos, batch)
end

---@param id ItypeId
---@param milliliters integer
local charges_in = function(id, milliliters) return id:obj():charges_per_volume(Volume.from_milliliter(milliliters)) end

local start_oven = function(get_oven)
  ---@param params ExamineParams
  return function(params)
    local oven = get_oven()
    local user, pos = params.user, params.pos
    local map = gapi.get_map()
    local full = oven.full_of[furn_at(map, pos)]
    if not full then error("Examined furniture cannot be fired: " .. furn_at(map, pos)) end

    local items = map:get_items_at(pos):items()
    local total = 0
    local fuel_present = false
    for _, item in ipairs(items) do
      if item:get_type() == oven.product then
        for _, line in ipairs(oven.has_product) do
          gapi.add_msg(line)
        end
        return
      elseif not made_of_any(item, oven.materials) then
        gapi.add_msg(MsgType.bad, string.format(oven.wrong_item, item:tname(1, false, 0)))
        return
      end
      fuel_present = true
      total = total + item:volume():to_milliliter()
    end
    if not fuel_present then
      gapi.add_msg(oven.no_material)
      return
    end

    -- Fabrication decreases the loss.
    local loss = 60 - 2 * user:get_skill_level(skill_fabrication)
    local charges = charges_in(oven.unfinished, (100 - loss) * total // 100)
    if charges < 1 then
      gapi.add_msg(oven.too_small)
      return
    end

    if not user:has_charges(oven.fire, oven.charges) then
      gapi.add_msg(oven.no_fire)
      return
    end
    local volume = Volume.from_milliliter(total)
    gapi.add_msg(string.format(oven.ready, gapi.format_volume(volume), gapi.volume_units_abbr()))
    if not gapi.query_yn(oven.confirm) then return end

    user:use_charges(oven.fire, oven.charges)
    map:clear_items_at(pos)
    set_furn(map, pos, full)
    put_batch(pos, oven.unfinished, charges)
    gapi.add_msg(oven.started)
  end
end

local empty_oven = function(get_oven)
  ---@param params ExamineParams
  return function(params)
    local oven = get_oven()
    local pos = params.pos
    local map = gapi.get_map()
    local empty = nil
    for empty_id, full_id in pairs(oven.full_of) do
      if full_id == furn_at(map, pos) then empty = empty_id end
    end
    if not empty then error("Examined furniture is not fired: " .. furn_at(map, pos)) end

    local items = map:get_items_at(pos):items()
    if #items == 0 then
      gapi.add_msg(oven.empty)
      set_furn(map, pos, empty)
      return
    end
    gapi.add_msg(oven.there)
    local left = oven.duration:to_turns() - items[1]:age():to_turns()
    if left > 0 then
      local hours = left // 3600
      local minutes = left // 60 + 1
      if minutes > 60 then
        local text = locale.vgettext(
          "It will finish burning in about %d hour.",
          "It will finish burning in about %d hours.",
          hours
        )
        gapi.add_msg(string.format(text, hours))
      elseif minutes > 30 then
        gapi.add_msg(locale.gettext("It will finish burning in less than an hour."))
      else
        gapi.add_msg(string.format(locale.gettext("It should take about %d minutes to finish burning."), minutes))
      end
      return
    end

    local total = 0
    for _, item in ipairs(items) do
      if item:get_type() == oven.unfinished or item:get_type() == oven.product then
        total = total + item:volume():to_milliliter()
        map:remove_item_at(pos, item)
      end
    end
    local charges = charges_in(oven.product, total)
    gapi.add_msg(string.format(oven.finished, charges))
    put_batch(pos, oven.product, charges)
    set_furn(map, pos, empty)
  end
end

local examine = {}

examine.kiln_empty = start_oven(kiln)
examine.kiln_full = empty_oven(kiln)
examine.arcfurnace_empty = start_oven(arcfurnace)
examine.arcfurnace_full = empty_oven(arcfurnace)

-- The colors of rock that each switch of the strange temple raises and lowers.
local switches = {
  t_switch_rg = { "red", "green" },
  t_switch_gb = { "green", "blue" },
  t_switch_rb = { "red", "blue" },
  t_switch_even = { "red", "green", "blue", every_other_row = true },
}

---@param params ExamineParams
examine.fswitch = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  if not gapi.query_yn(string.format(locale.gettext("Flip the %s?"), ter_name(map, pos))) then return look(params) end
  local switch = switches[ter_at(map, pos)] or {}
  local swaps = {}
  for _, color in ipairs(switch) do
    swaps["t_rock_" .. color] = "t_floor_" .. color
    swaps["t_floor_" .. color] = "t_rock_" .. color
  end
  user:mod_moves(-100)
  for row = 0, 5 do
    if not switch.every_other_row or row % 2 == 1 then
      for x = 0, map:get_map_size() - 1 do
        local tile = TripointBubMs.new(x, pos.y + row, pos.z)
        local swapped = swaps[ter_at(map, tile)]
        if swapped then set_ter(map, tile, swapped) end
      end
    end
  end
  gapi.add_msg(MsgType.warning, locale.gettext("You hear the rumble of rock shifting."))
  gapi.add_timed_event({ type = "temple_spawn", delay = TimeDuration.from_turns(3) })
end

---@param params ExamineParams
examine.pedestal_wyrm = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local items = map:get_items_at(pos):items()
  if #items == 0 then return end
  if
    items[1]:get_type() ~= item_eye
    or not gapi.query_yn(locale.gettext("Remove the petrified eye from the pedestal?"))
  then
    look(params)
    gapi.add_msg(locale.gettext("You decided to leave the petrified eye on the pedestal…"))
    return
  end
  map:clear_items_at(pos)
  user:i_add_or_drop(gapi.create_item(item_eye, -1))

  -- Send in a few wyrms to start things off.
  gapi.send_event("awakes_dark_wyrms")
  local wyrm = MonsterTypeId.new("mon_dark_wyrm")
  local z = gapi.get_avatar():get_pos_ms().z
  for y = 0, map:get_map_size() - 1 do
    for x = 0, map:get_map_size() - 1 do
      local tile = TripointBubMs.new(x, y, z)
      if ter_at(map, tile) == "t_orifice" then gapi.place_critter_around(wyrm, tile, 1) end
    end
  end

  gapi.sound({
    pos = pos,
    volume = 100,
    category = "combat",
    text = locale.gettext("an ominous grinding noise…"),
    id = "misc",
    variant = "stones_grinding",
  })
  gapi.add_msg(locale.gettext("The pedestal sinks into the ground…"))
  set_ter(map, pos, "t_rock_floor")
  gapi.add_timed_event({ type = "spawn_wyrms", delay = TimeDuration.from_turns(gapi.rng(30, 60)) })
end

---@param params ExamineParams
examine.pedestal_temple = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local items = map:get_items_at(pos):items()
  local lies_there = #items > 0 and items[1]:get_type() == item_eye
  if
    not lies_there
    and not (
      user:has_item_with_id(item_eye, false)
      and gapi.query_yn(locale.gettext("Place your petrified eye on the pedestal?"))
    )
  then
    gapi.add_msg(
      locale.gettext(
        "This pedestal is engraved in eye-shaped diagrams, and has a large semi-spherical indentation at the top."
      )
    )
    return
  end
  if not lies_there then user:use_amount(item_eye, 1) end
  gapi.add_msg(locale.gettext("The pedestal sinks into the ground…"))
  set_ter(map, pos, "t_dirt")
  if lies_there then map:clear_items_at(pos) end
  gapi.add_timed_event({ type = "temple_open", delay = TimeDuration.from_seconds(10) })
end

-- Amorphous bodies slip through bars.
---@param params ExamineParams
examine.bars = function(params)
  local user, pos = params.user, params.pos
  if not user:has_trait(trait_amorphous) then return look(params) end
  local map = gapi.get_map()
  local encumbered = function(part) return user:get_part_encumbrance(part) >= 10 end
  -- Most likely places for rigid gear that would catch on the bars.
  if encumbered(body_torso) and encumbered(body_head) and (encumbered(body_foot_l) or encumbered(body_foot_r)) then
    local text = locale.gettext("Your amorphous body could slip though the %s, but your cumbersome gear can't.")
    gapi.add_msg(MsgType.info, string.format(text, ter_name(map, pos)))
    return
  end
  if not gapi.query_yn(string.format(locale.gettext("Slip through the %s?"), ter_name(map, pos))) then
    return look(params)
  end
  user:mod_moves(-2)
  gapi.add_msg(locale.gettext("You slide right between the bars."))
  user:set_pos_ms(pos)
end

-- The pits that a plank can cover.
local covered_pits = {
  t_pit = "t_pit_covered",
  t_pit_spiked = "t_pit_spiked_covered",
  t_pit_glass = "t_pit_glass_covered",
}

---@param params ExamineParams
examine.pit = function(params)
  local user, pos = params.user, params.pos
  if not user:crafting_inventory():has_components(item_2x4, 1) then return look(params) end
  if not gapi.query_yn(locale.gettext("Place a plank over the pit?")) then return end
  user:consume_component(item_2x4, 1)
  local map = gapi.get_map()
  local covered = covered_pits[ter_at(map, pos)]
  if covered then set_ter(map, pos, covered) end
  gapi.add_msg(locale.gettext("You place a plank of wood over the pit."))
  user:mod_moves(-1)
end

---@param params ExamineParams
examine.pit_covered = function(params)
  local user, pos = params.user, params.pos
  if not gapi.query_yn(locale.gettext("Remove cover?")) then return look(params) end
  local map = gapi.get_map()
  gapi.add_msg(locale.gettext("You remove the plank."))
  map:create_item_at(user:get_pos_ms(), item_2x4, -1)
  local here = ter_at(map, pos)
  for open, covered in pairs(covered_pits) do
    if here == covered then set_ter(map, pos, open) end
  end
  user:mod_moves(-1)
end

---@param params ExamineParams
examine.slot_machine = function(params)
  local user = params.user
  local price = 10
  local played = false
  while true do
    if user.cash < price * 100 then
      gapi.add_msg(MsgType.info, string.format(locale.gettext("You need $%d to play."), price))
      return
    end
    local question = played and locale.gettext("Play again for $%d?") or locale.gettext("Insert $%d?")
    if not gapi.query_yn(string.format(question, price)) then return end
    user.cash = user.cash - price * 100
    played = true
    local won = 0
    local text = locale.gettext("No win.")
    if one_in(5) then
      won, text = price, locale.gettext("Three cherries… you get your money back!")
    elseif one_in(20) then
      won, text = 50, locale.gettext("Three bells… you win $%d!")
    elseif one_in(50) then
      won, text = 200, locale.gettext("Three stars… you win $%d!")
    elseif one_in(1000) then
      won, text = 3000, locale.gettext("JACKPOT!  You win $%d!")
    end
    gapi.popup(string.format(text, won))
    user.cash = user.cash + won * 100
  end
end

---Takes a harvested item, or drops it if it does not fit or `drop` is set.
---@param user Character
---@param id string
---@param drop boolean
local harvest = function(user, id, drop)
  local item = gapi.create_item(ItypeId.new(id), -1)
  if item:has_flag(flag_forage_poison) and one_in(10) then
    item:set_flag(flag_hidden_poison)
    item.poison = gapi.rng(2, 7)
  end
  if item:has_flag(flag_forage_hallu) and not item:has_flag(flag_hidden_poison) and one_in(10) then
    item:set_flag(flag_hidden_hallu)
  end
  if
    not drop
    and user:can_pick_volume(item:volume())
    and user:can_pick_weight(item:weight(), not gapi.get_option_bool("DANGEROUS_PICKUPS"))
  then
    tell(user, string.format(locale.gettext("You harvest: %s."), item:tname(1, true, 0)))
    user:add_item(item)
  else
    tell(user, string.format(locale.gettext("You harvest and drop: %s."), item:tname(1, true, 0)))
    gapi.get_map():add_item(user:get_pos_ms(), item)
  end
end

---@param params ExamineParams
examine.flower_cactus = function(params)
  local user, pos = params.user, params.pos
  if gapi.current_turn():season_index() == season_winter then
    gapi.add_msg(MsgType.info, locale.gettext("This flower is dead.  You can't get it."))
    return look(params)
  end
  local map = gapi.get_map()
  local name = map:get_furn_at(pos):obj():name()
  if not gapi.query_yn(string.format(locale.gettext("Pick %s?"), name)) then return look(params) end
  if one_in(6) then
    gapi.add_msg(MsgType.bad, locale.gettext("The cactus' nettles sting you!"))
    user:apply_damage(nil, arm_l:int_id(), 4, false)
    user:apply_damage(nil, arm_r:int_id(), 4, false)
  end
  set_furn(map, pos, "f_null")
  harvest(user, "cactus_pad", false)
  harvest(user, "seed_cactus", false)
end

-- The tile itself and then its neighbors, in the order the C++ spiral visited them.
local around = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 }, { -1, 1 }, { -1, 0 }, { -1, -1 }, { 0, -1 }, { 1, -1 } }

---A spider egg sack that can be harvested for eggs, at the risk of waking the spiders.
---@param spider string
local egg_sack = function(spider)
  ---@param params ExamineParams
  return function(params)
    local user, pos = params.user, params.pos
    local map = gapi.get_map()
    local name = map:get_furn_at(pos):obj():name()
    if not gapi.query_yn(string.format(locale.gettext("Harvest the %s?"), name)) then return look(params) end
    set_furn(map, pos, "f_egg_sacke")
    local count = 0
    if one_in(2) then
      for _, offset in ipairs(around) do
        if one_in(3) then
          local tile = pos + TripointRelMs.new(offset[1], offset[2], 0)
          if gapi.place_critter_around(MonsterTypeId.new(spider), tile, 0) then count = count + 1 end
        end
      end
    end
    for _ = 1, gapi.rng(4, 20) do
      harvest(user, "spider_egg", count >= 1)
    end
    if count == 1 then
      gapi.add_msg(MsgType.warning, string.format(locale.gettext("A spiderling bursts from the %s!"), name))
    elseif count >= 1 then
      gapi.add_msg(MsgType.warning, string.format(locale.gettext("Spiderlings burst from the %s!"), name))
    end
  end
end

examine.egg_sackbw = egg_sack("mon_spider_widow_giant_s")
examine.egg_sackcs = egg_sack("mon_spider_cellar_giant_s")
examine.egg_sackws = egg_sack("mon_spider_web_s")

return examine
