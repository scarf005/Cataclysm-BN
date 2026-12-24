-- Examine actions of vats, taps and machines, by the name that terrain and furniture give in `examine_action`.

local common = require("lua/examine_common")
local furn_at, set_furn, set_ter = common.furn_at, common.set_furn, common.set_ter
local look, fill, find_flag_near = common.look, common.fill, common.find_flag_near
local add_choice = common.add_choice

local skill_cooking = SkillId.new("cooking")
local quality_drill = QualityId.new("DRILL")
local quality_hammer = QualityId.new("HAMMER")
local item_maple_sap = ItypeId.new("maple_sap")
local item_tree_spile = ItypeId.new("tree_spile")
local item_womb = ItypeId.new("embryo_empty")
local item_dna = ItypeId.new("dna")
local fault_nonsterile = FaultId.new("fault_bionic_nonsterile")
local flag_radio_mod = JsonFlagId.new("RADIO_MOD")
local flag_varsize = JsonFlagId.new("VARSIZE")
local flag_fit = JsonFlagId.new("FIT")

local vat_milliliters = 50000
local pickup_range = 6

local examine = {}

---@param item Item
---@return string
local name_of = function(item) return item:tname(1, true, 0) end

---How full a vat with this brew is.
---@param text string
---@param brew Item
---@return string
local vat_text = function(text, brew)
  local percent = brew:volume():to_milliliter() * 100.0 / vat_milliliters
  return string.format(text, name_of(brew), brew.charges, percent)
end

---Moves everything but the first brew next to the vat, since the vat takes no other items.
---@param map Map
---@param pos TripointBubMs
---@return Item? brew
local keep_one_brew = function(map, pos)
  local brew
  local stack = map:get_items_at(pos)
  for _, item in ipairs(stack:items()) do
    if item:is_brewable() and not brew then
      brew = item
    else
      stack:insert(map:detach_item_at(pos, item))
    end
  end
  return brew
end

---Lets the user pick a brew that they carry.
---@param user Character
---@return ItypeId?
local choose_brew = function(user)
  local types, seen = {}, {}
  for _, item in ipairs(user:items_with(function(item) return item:is_brewable() end)) do
    local id = item:get_type()
    if not seen[id:str()] then
      seen[id:str()] = true
      table.insert(types, id)
    end
  end
  if #types == 0 then
    gapi.add_msg(MsgType.info, locale.gettext("You have no brew to ferment."))
    return nil
  end
  if #types == 1 then
    local question = string.format(locale.gettext("Set %s in the vat?"), types[1]:obj():get_name(1))
    return gapi.query_yn(question) and types[1] or nil
  end
  local menu = UiList.new()
  menu:text(locale.gettext("Use which brew?"))
  for index, id in ipairs(types) do
    menu:add(index - 1, id:obj():get_name(1))
  end
  return types[menu:query() + 1]
end

---@param params ExamineParams
examine.fvat_empty = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local brew = keep_one_brew(map, pos)
  local charges, vat_full, ferment = 0, false, false
  local brew_type
  if brew then
    brew_type = brew:get_type()
    charges = brew.charges
    gapi.add_msg(vat_text(locale.gettext("This keg contains %s (%d), %0.f%% full."), brew))
    local menu = UiList.new()
    menu:text(locale.gettext("Select an action"))
    add_choice(menu, {
      text = string.format(locale.gettext("Add more %s to the vat"), brew_type:obj():get_name(1)),
      enable = user:charges_of(brew_type) > 0,
    })
    add_choice(menu, {
      text = string.format(locale.gettext("Remove %s from the vat"), name_of(brew)),
      enable = brew:is_liquid(),
    })
    add_choice(menu, { text = locale.gettext("Start fermenting cycle") })
    local choice = menu:query()
    if choice == 1 then return gapi.handle_liquid_in_place({ item = brew }) end
    if choice ~= 0 and choice ~= 2 then return gapi.add_msg(locale.gettext("Never mind.")) end
    ferment = choice == 2
  else
    gapi.add_msg(locale.gettext("This keg is empty."))
    brew_type = choose_brew(user)
    if not brew_type then return end
  end

  if not ferment then
    local age = gapi.current_turn() - gapi.start_of_cataclysm()
    local added = gapi.create_old_item({ type = brew_type, age = age })
    added.charges = charges
    for _ = 1, user:charges_of(brew_type) do
      user:use_charges(brew_type, 1)
      added.charges = added.charges + 1
      vat_full = added:volume():to_milliliter() >= vat_milliliters
      if vat_full then break end
    end
    gapi.add_msg(string.format(locale.gettext("Set %s in the vat."), brew_type:obj():get_name(1)))
    gapi.add_msg(vat_text(locale.gettext("The keg now contains %s (%d), %0.f%% full."), added))
    map:clear_items_at(pos)
    map:add_item_unchecked(pos, added)
    user:mod_moves(-2000)
    if not vat_full then ferment = gapi.query_yn(locale.gettext("Start fermenting cycle?")) end
  end
  if not vat_full and not ferment then return end

  assert(map:get_items_at(pos):items()[1]):set_age(TimeDuration.from_turns(0))
  set_furn(pos, "f_fvat_full")
  if vat_full then
    gapi.add_msg(locale.gettext("The vat is full, so you close the lid and start the fermenting cycle."))
  else
    gapi.add_msg(locale.gettext("You close the lid and start the fermenting cycle."))
  end
end

---@param params ExamineParams
examine.fvat_full = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  if map:get_items_at(pos):count() == 0 then
    gdebug.debugmsg("fvat_full was empty!")
    return set_furn(pos, "f_fvat_empty")
  end
  for _, item in ipairs(map:get_items_at(pos):items()) do
    if not item:is_liquid() then
      gapi.add_msg(string.format(locale.gettext("You remove %s from the vat."), name_of(item)))
      map:add_item(user:get_pos_ms(), map:detach_item_at(pos, item))
    end
  end
  local brew = map:get_items_at(pos):items()[1]
  if not brew then return set_furn(pos, "f_fvat_empty") end

  local name = name_of(brew)
  if not brew:is_brewable() then
    gapi.add_msg(string.format(locale.gettext("There's a vat of fermented %s there."), name))
    gapi.handle_liquid_in_place({ item = brew })
    if map:get_items_at(pos):count() == 0 then
      gapi.add_msg(string.format(locale.gettext("You squeeze the last drops of %s from the vat."), name))
      set_furn(pos, "f_fvat_empty")
    end
    return
  end

  gapi.add_msg(string.format(locale.gettext("There's a vat of %s set to ferment there."), name))
  local duration, age = brew:brewing_time(), brew:age()
  if age < duration then
    local hours = (duration - age):to_hours()
    if hours < 1 then
      gapi.add_msg(locale.gettext("It will finish brewing in less than an hour."))
    else
      local text =
        locale.vgettext("It will finish brewing in about %d hour.", "It will finish brewing in about %d hours.", hours)
      gapi.add_msg(string.format(text, hours))
    end
    return
  end
  if not gapi.query_yn(locale.gettext("Finish brewing?")) then return end
  local results, charges = brew:brewing_results(), brew.charges
  map:clear_items_at(pos)
  for _, result in ipairs(results) do
    local booze = gapi.create_old_item({ type = result, age = age, charges = charges })
    if booze:is_liquid() then
      gapi.add_msg(string.format(locale.gettext("The %s is now ready for bottling."), name_of(booze)))
    end
    map:add_item_unchecked(pos, booze)
  end
  user:mod_moves(-500)
  user:practice(skill_cooking, math.min(duration:to_minutes() // 10, 100), 99, false)
end

---Lets the player choose a container for sap and puts it under the tap.
---@param map Map
---@param pos TripointBubMs
local place_sap_container = function(map, pos)
  local container = gapi.inv_map_splice({
    title = locale.gettext("Which container?"),
    failure = "",
    radius = pickup_range,
    check = function(it) return it.item:remaining_capacity_for_id(item_maple_sap, true) > 0 end,
  })
  if container then
    map:add_item_here(pos, container:detach())
  else
    gapi.add_msg(MsgType.info, locale.gettext("No container added.  The sap will just spill on the ground."))
  end
end

---@param params ExamineParams
examine.tree_maple = function(params)
  local user, pos = params.user, params.pos
  if not user:has_quality(quality_drill) then
    gapi.add_msg(MsgType.info, locale.gettext("You need a tool to drill the crust to tap this maple tree."))
    return
  end
  if not user:has_quality(quality_hammer) then
    gapi.add_msg(
      MsgType.info,
      locale.gettext("You need a tool to hammer the spile into the crust to tap this maple tree.")
    )
    return
  end
  if not user:crafting_inventory():has_components(item_tree_spile, 1) then
    local text = locale.gettext("You need a %s to tap this maple tree.")
    gapi.add_msg(MsgType.info, string.format(text, item_tree_spile:obj():get_name(1)))
    return
  end
  user:consume_component(item_tree_spile, 1)
  user:mod_moves(-2000)
  local map = gapi.get_map()
  set_ter(pos, "t_tree_maple_tapped")
  place_sap_container(map, pos)
end

---@param params ExamineParams
---@param container Item?
local remove_tap = function(params, container)
  local user, pos = params.user, params.pos
  if not user:has_quality(quality_hammer) then
    gapi.add_msg(MsgType.info, locale.gettext("You need a hammering tool to remove the spile from the crust."))
    return
  end
  local map = gapi.get_map()
  local spile = gapi.create_item(item_tree_spile, -1)
  gapi.add_msg(string.format(locale.gettext("You remove the %s."), name_of(spile)))
  map:add_item(user:get_pos_ms(), spile)
  if container then map:add_item(user:get_pos_ms(), container:detach()) end
  map:clear_items_at(pos)
  user:mod_moves(-2000)
  set_ter(pos, "t_tree_maple")
end

---@param params ExamineParams
examine.tree_maple_tapped = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local container = map:get_items_at(pos):items()[1]
  if container and not container:is_bucket() and not container:is_watertight_container() then container = nil end
  local sap = container and container:get_contents()[1]
  if sap and sap:get_type() ~= item_maple_sap then sap = nil end

  local sap_name = item_maple_sap:obj():get_name(1)
  local menu = UiList.new()
  add_choice(menu, { text = locale.gettext("Remove tap") })
  add_choice(menu, {
    text = string.format(locale.gettext("Add a container to receive the %s"), sap_name),
    enable = container == nil,
  })
  add_choice(menu, {
    text = string.format(locale.gettext("Harvest current %s (%d)"), sap_name, sap and sap.charges or 0),
    enable = sap ~= nil,
  })
  add_choice(menu, { text = locale.gettext("Remove container"), enable = container ~= nil })
  menu:text(locale.gettext("Select an action"))
  local choice = menu:query()
  if choice == 0 then
    remove_tap(params, container)
  elseif choice == 1 then
    place_sap_container(map, pos)
  elseif choice == 2 then
    gapi.handle_liquid_in_place({ item = sap, radius = pickup_range })
  elseif choice == 3 and container then
    gapi.pick_up(container)
  end
end

---Weighs what lies in the compactor. Nil, after telling why, if it cannot be made into this metal.
---@param items Item[]
---@param metal MaterialTypeRaw
---@return integer? milligrams
local weigh_scrap = function(items, metal)
  local accepted = { [metal:str_id():str()] = true }
  for _, id in ipairs(metal:compact_accepts()) do
    accepted[id:str()] = true
  end
  local total = 0
  for _, item in ipairs(items) do
    local materials = item:made_of()
    local pure = #materials > 0
    for _, id in ipairs(materials) do
      pure = pure and accepted[id:str()] == true
    end
    if not pure then
      local text = locale.gettext("You realize this isn't going to work because %1$s is not made purely of %2$s.")
      gapi.add_msg(fill(text, name_of(item), metal:name()))
      return nil
    end
    if item:is_container() and not item:is_container_empty() then
      local text =
        locale.gettext("You realize this isn't going to work because %1$s has not been emptied of its contents.")
      gapi.add_msg(fill(text, name_of(item)))
      return nil
    end
    total = total + item:weight():to_milligram()
  end
  if total <= 0 then
    local text = locale.gettext("There is no %1$s in the compactor.  Drop some metal items onto it and try again.")
    gapi.add_msg(fill(text, metal:name()))
    return nil
  end
  return total
end

---One item of a type, to weigh and name it. Its charges are 1 if it is counted by them.
---@param id ItypeId
---@return Item
local sample = function(id)
  local item = gapi.create_item(id, -1)
  if item:is_stackable() then item.charges = 1 end
  return item
end

---@param params ExamineParams
examine.recycle_compactor = function(params)
  local pos = params.pos
  local metals = gapi.get_compactable_materials()
  local menu = UiList.new()
  menu:text(locale.gettext("Recycle what metal?"))
  for index, id in ipairs(metals) do
    menu:add(index - 1, id:obj():name())
  end
  local chosen = metals[menu:query() + 1]
  if not chosen then return gapi.add_msg(locale.gettext("Never mind.")) end
  local metal = chosen:obj()

  local map = gapi.get_map()
  local total = weigh_scrap(map:get_items_at(pos):items(), metal)
  if not total then return end

  -- The machine loses some of the metal: 80 % remains on average.
  local expected = math.floor(total * 0.8)
  local products = metal:compacts_into()
  local outputs = UiList.new()
  outputs:text(
    fill(
      locale.gettext("Compact %1$.3f %2$s of %3$s into:"),
      gapi.convert_weight(Mass.from_milligram(total)),
      gapi.weight_units(),
      metal:name()
    )
  )
  for index, id in ipairs(products) do
    local product = sample(id)
    local amount = expected // product:weight():to_milligram()
    outputs:add(index - 1, fill(locale.gettext("about %1$d %2$s"), amount, product:tname(amount, true, 0)))
  end
  local first = outputs:query() + 1
  if not products[first] then return gapi.add_msg(locale.gettext("Never mind.")) end

  map:clear_items_at(pos)
  local left = math.floor(total * (gapi.rng(6, 9) / 10.0))
  gapi.sound({
    pos = pos,
    volume = "80 dB",
    category = "combat",
    text = locale.gettext("Ka-klunk!"),
    id = "tool",
    variant = "compactor",
  })
  -- What is too little for the chosen product becomes smaller ones.
  local largest
  for index = first, #products do
    local weight = sample(products[index]):weight():to_milligram()
    local count = left // weight
    left = left - count * weight
    if count > 0 then
      map:spawn_items({ pos = pos, item = products[index], count = count, charges = 1 })
      largest = largest or index
    end
  end
  if not largest then
    gapi.add_msg(locale.gettext("The compactor chews up all the items in its hopper."))
    gapi.add_msg(fill(locale.gettext('The compactor beeps: "No %1$s to process!"'), metal:name()))
  elseif largest ~= first then
    gapi.add_msg(fill(locale.gettext('The compactor beeps: "Insufficient %1$s!"'), metal:name()))
    gapi.add_msg(locale.gettext("It spits out an assortment of smaller pieces instead."))
  end
end

---How long a clone of this monster grows: 12 hours for each step of its size.
---@param id string
---@return integer turns
local turns_to_clone = function(id)
  local monster = MonsterTypeId.new(id)
  if monster:is_null() or not monster:is_valid() then return 43200 end
  local size = monster:obj().size --[[@as integer]]
  return 43200 * math.max(1, size + 1)
end

---Now and then a clone grows into a monster that its kind would evolve into.
---@param id string
---@return string? id
local roll_upgrade = function(id)
  if gapi.rng(1, 100) >= 90 then return nil end
  local entries = monster_groups.get_group(MonsterTypeId.new(id):obj().upgrade_group).monsters
  local total = 0
  for _, entry in ipairs(entries) do
    total = total + entry.frequency
  end
  if #entries == 0 then return nil end
  local roll = gapi.rng(1, total)
  for _, entry in ipairs(entries) do
    roll = roll - entry.frequency
    if roll <= 0 then return entry.name:str() end
  end
end

---@param user Character
---@param pos TripointBubMs
local start_cloning = function(user, pos)
  local womb
  for _, item in ipairs(user:wielded_items()) do
    if not womb and item:get_type() == item_womb and not item:has_fault(fault_nonsterile) then womb = item end
  end
  if not womb then
    gapi.popup(locale.gettext("You need a sterilized artificial womb and DNA to begin incubation."))
    return
  end
  if womb:has_flag(flag_radio_mod) then
    gapi.popup(locale.gettext("You need to remove the radio mod first."))
    return
  end
  local samples = user:items_with(function(item) return item:get_type() == item_dna end)
  if #samples == 0 then
    gapi.popup(locale.gettext("You have no valid specimen samples."))
    return
  end
  local menu = UiList.new()
  menu:text(locale.gettext("Select specimen sample:"))
  for index, item in ipairs(samples) do
    local time = TimeDuration.from_turns(turns_to_clone(item:get_var_str("specimen_sample", "")))
    menu:add(index - 1, string.format("%s [%s]", item:display_name(1), tostring(time)))
  end
  local chosen = samples[menu:query() + 1]
  if not chosen then return end
  user:mod_moves(-250)

  local specimen = chosen:get_var_str("specimen_sample", "")
  local name = chosen:get_var_str("specimen_name", "")
  womb:detach()
  -- Any sample of the same monster will do, so the first one is used up.
  for _, item in ipairs(samples) do
    if item:get_var_str("specimen_sample", "") == specimen then
      if item.charges <= 1 then
        user:remove_carrier(item)
      else
        item:mod_charges(-1)
      end
      break
    end
  end

  gapi.add_msg(MsgType.info, locale.gettext("The cloning vat begins its rapid incubation process."))
  local map = gapi.get_map()
  set_furn(pos, "f_cloning_vat_active")
  local clone = gapi.create_item(ItypeId.new("fake_cloning_vat_item"), -1)
  local upgrade = roll_upgrade(specimen)
  clone:set_var_str("specimen_name", upgrade and MonsterTypeId.new(upgrade):obj():nname(1) or name)
  clone:set_var_str("specimen_sample", upgrade or specimen)
  clone:set_counter(turns_to_clone(specimen))
  clone:activate()
  map:add_item_unchecked(pos, clone)
end

---@param pos TripointBubMs
---@param clone Item
local cancel_cloning = function(pos, clone)
  local time = tostring(TimeDuration.from_turns(clone:get_counter()))
  local menu = UiList.new()
  menu:text(locale.gettext("What to do with the active cloning vat?"))
  menu:add(0, string.format(locale.gettext("Cancel incubation (%s left)"), time))
  if menu:query() ~= 0 then return end
  if not gapi.query_yn(locale.gettext("Cancel incubation process?  This will kill the specimen inside.")) then
    return
  end
  gapi.sound({
    pos = pos,
    volume = "50 dB",
    category = "alarm",
    text = locale.gettext("beep!"),
    id = "misc",
    variant = "beep",
  })
  local map = gapi.get_map()
  map:remove_item_at(pos, clone)
  local part = assert(({ "arm", "leg", "fetus" })[gapi.rng(1, 3)])
  local remains = gapi.create_item(ItypeId.new(part), 1)
  local womb = gapi.create_item(item_womb, 1)
  womb:add_fault(fault_nonsterile)
  map:add_item_unchecked(pos, womb)
  map:add_item_unchecked(pos, remains)
  set_furn(pos, "f_cloning_vat")
end

---@param params ExamineParams
examine.cloning_vat_examine = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local item = map:get_items_at(pos):items()[1]
  if furn_at(map, pos) == "f_cloning_vat_active" then
    if item then cancel_cloning(pos, item) end
    return
  end
  local menu = UiList.new()
  menu:text(locale.gettext("What to do with the cloning vat?"))
  menu:add(0, item and locale.gettext("Get contents") or locale.gettext("Begin incubation"))
  if menu:query() ~= 0 then return end
  if not item then return start_cloning(user, pos) end
  if gapi.query_yn(string.format(locale.gettext("Take %s from the cloning vat?"), name_of(item))) then
    user:wield_detached(map:detach_item_at(pos, item))
  end
end

---Uses up what a requirement asks for. If something is missing, tells what, and returns false.
---@param user Character
---@param requirement RequirementData
---@return boolean
local pay = function(user, requirement)
  if not user:has_requirement(requirement) then
    gapi.popup(requirement:list_missing())
    return false
  end
  user:use_requirement(requirement)
  return true
end

---Lets the player choose what a nanofabricator template makes.
---@param template Item
---@return ItypeId?
local choose_nanofab_product = function(template)
  local ids = {}
  if template:has_var("NANOFAB_GROUP_ID") then
    ids = gapi.get_item_group_types(template:get_var_str("NANOFAB_GROUP_ID", ""))
  elseif template:has_var("NANOFAB_ITEM_ID") then
    ids = { ItypeId.new(template:get_var_str("NANOFAB_ITEM_ID", "")) }
  end
  if #ids <= 1 then return ids[1] end
  local menu = UiList.new()
  menu:text(locale.gettext("Choose a recipe:"))
  for index, id in ipairs(ids) do
    local units = math.max(1, id:obj().volume:to_milliliter() // 250)
    menu:add(index - 1, string.format("%s [%d]", id:obj():get_name(1), units * 5))
  end
  return ids[menu:query() + 1]
end

---@param params ExamineParams
examine.nanofab = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local outlet = find_flag_near(pos, "NANOFAB_BODY")
  if not outlet then return end
  local template = gapi.inv_map_splice({
    title = locale.gettext("Introduce nanofabricator template:"),
    failure = locale.gettext("You don't have any usable templates."),
    radius = pickup_range,
    check = function(it) return it.item:has_var("NANOFAB_GROUP_ID") or it.item:has_var("NANOFAB_ITEM_ID") end,
  })
  local id = template and choose_nanofab_product(template)
  if not id then return end

  local product = gapi.create_item(id, -1)
  if product:is_liquid() then
    local input = PopupInputStr.new()
    input:title(locale.gettext("Dispense how many units?"))
    input:width(5)
    input:text("1")
    product = gapi.create_item(id, input:query_int())
  end
  local units = math.max(1, product:volume():to_milliliter() // 250)
  if not pay(user, assert(requirements.get("nanofabricator")) * units) then return end
  if product:is_armor() and product:has_flag(flag_varsize) then product:set_flag(flag_fit) end
  if product:is_liquid() then return gapi.handle_all_liquid(product, pickup_range) end
  map:add_item(outlet, product)
end

---@param params ExamineParams
examine.nanoforge = function(params)
  local text = locale.gettext("Use the superalloy forge? Requires 1 sheet metal and 5 nanomaterial canisters.")
  if not gapi.query_yn(text) then return look(params) end
  local map = gapi.get_map()
  local outlet = find_flag_near(params.pos, "NANOFORGE_BODY")
  if not outlet then return end
  local product = gapi.create_item(ItypeId.new("alloy_sheet"), -1)
  if pay(params.user, assert(requirements.get("superalloy_forge"))) then map:add_item(outlet, product) end
end

return examine
