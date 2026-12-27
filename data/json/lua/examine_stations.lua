-- Examine actions of fireplaces, furnaces, cookers and portals, by the name that terrain and
-- furniture give in `examine_action`.

require("lua/lib/methods")
local common = require("lua/examine_common")
local look, fill = common.look, common.fill
local run_menu, pick = require("lua/examine_menu").run_menu, require("lua/examine_menu").pick
local cooker = require("lua/multicooker")

local ACT_CLEAR_RUBBLE = ActivityTypeId.new("ACT_CLEAR_RUBBLE")
local bionic_lighter = BionicDataId.new("bio_lighter")
local field_fire = FieldTypeId.new("fd_fire")
local flag_closes_portal = JsonFlagId.new("CLOSES_PORTAL")
local item_battery = "battery"
local item_portal_key = ItypeId.new("power_portal_key")
local item_translocation_caster = ItypeId.new("translocation_caster")
local quality_dig = QualityId.new("DIG")
local trait_burrow = MutationBranchId.new("BURROW")

-- These fuels can also come from the ground near the furniture.
local ground_fuels = { charcoal = true, coal_lump = true }
local pickup_range = 6
local maximum_batches = 50
-- What a menu returns if it has no entries.
local menu_without_entries = -1024

local examine = require("lua/gas_station").examine

---Whether an item put up the furniture on a tile, so that it can be taken down again.
---@param pos TripointBubMs
---@return boolean
local is_deployed = function(pos)
  local item = gapi.get_map():get_furn_at(pos):obj().deployed_item
  return not item:is_null() and item:str() ~= ""
end

---@param params ExamineParams
examine.deployed_furniture = function(params)
  local map, pos = gapi.get_map(), params.pos
  local name = map:furn_name_at(pos)
  if not gapi.query_yn(fill(locale.gettext("Take down the %s?"), name)) then return end
  params.user:tell({ kind = MsgType.info, text = fill(locale.gettext("You take down the %s."), name) })
  map:take_down_furniture(pos, pos)
end

---@param params ExamineParams
local get_items = function(params)
  look(params)
  gapi.pick_up_at(params.pos)
end

---What a tile says when it changes, what the change is called, and how to do it.
---@param pos TripointBubMs
---@return { message: string, prompt: string, apply: fun() }
local transformation = function(pos)
  local map = gapi.get_map()
  if map:furn_id_at(pos) ~= "f_null" then
    local furn = map:get_furn_at(pos):obj()
    return {
      message = furn:examine_message(),
      prompt = furn:examine_prompt(),
      apply = function() map:set_furn_at(pos, furn.transforms_into:int_id()) end,
    }
  end
  local ter = map:get_ter_at(pos):obj()
  return {
    message = ter:examine_message(),
    prompt = ter:examine_prompt(),
    apply = function() map:set_ter_at(pos, ter.transforms_into:int_id()) end,
  }
end

---@param params ExamineParams
examine.transform = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local has_items = map:get_items_at(pos):count() > 0
  local deployed = is_deployed(pos)
  local can_climb = map:has_flag_at("CLIMBABLE", pos) or map:has_flag_at("CLIMB_SIMPLE", pos)
  local result = transformation(pos)
  local change = function()
    if result.message ~= "" then gapi.add_msg(result.message) end
    result.apply()
    user:mod_moves(-200)
  end
  if not has_items and not deployed and not can_climb then return change() end

  local prompt = result.prompt
  local name = map:furn_name_at(pos)
  ---@type ExamineMenuEntry[]
  local entries = {}
  if has_items then
    entries[#entries + 1] = {
      text = locale.gettext("Get items"),
      hotkey = "g",
      run = function() get_items(params) end,
    }
  end
  entries[#entries + 1] = {
    text = prompt ~= "" and prompt or locale.gettext("Transform furniture"),
    hotkey = "t",
    run = change,
  }
  if deployed then
    entries[#entries + 1] = {
      text = string.format(locale.gettext("Take down the %s"), name),
      hotkey = "T",
      run = function()
        gapi.add_msg(MsgType.info, string.format(locale.gettext("You take down the %s."), name))
        gapi.get_map():take_down_furniture(pos, pos)
      end,
    }
  end
  if can_climb then
    entries[#entries + 1] = {
      text = string.format(locale.gettext("Climb %s"), name),
      hotkey = "c",
      run = function() gapi.call_builtin_examine("chainfence", user, pos) end,
    }
  end
  if not run_menu(locale.gettext("Select an action"), entries) then look(params) end
end

---@param params ExamineParams
examine.rubble = function(params)
  local user, pos = params.user, params.pos
  local minutes
  if user:has_quality(quality_dig, 3) or user:has_trait(trait_burrow) then
    minutes = 1
  elseif user:has_quality(quality_dig, 2) then
    minutes = 2
  else
    gapi.add_msg(MsgType.info, locale.gettext("If only you had a shovel…"))
    return
  end
  local map = gapi.get_map()
  local occupied = map:get_vehicle_at(pos)
    or map:get_trap_at(pos):str_id():str() ~= "tr_null"
    or gapi.get_creature_at(pos)
  local question = string.format(locale.gettext("Clear up that %s?"), map:furn_name_at(pos))
  if occupied and not gapi.query_yn(question) then return end
  local duration = TimeDuration.from_minutes(minutes)
  user:assign_lua_activity({ type = ACT_CLEAR_RUBBLE, duration = duration, pos = pos })
end

---@param params ExamineParams
examine.fireplace = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local name = map:furn_name_at(pos)
  local fire = field_fire:int_id()
  local burning = map:has_field_at(pos, fire) or map:has_flag_at("USABLE_FIRE", pos)

  ---@type ExamineMenuEntry[]
  local entries = {
    {
      text = locale.gettext("Get items"),
      hotkey = "g",
      run = function() get_items(params) end,
    },
  }
  if burning then
    entries[#entries + 1] = {
      text = locale.gettext("Extinguish fire"),
      hotkey = "e",
      run = function()
        map:remove_field_at(pos, fire)
        user:mod_moves(-200)
        local text = locale.gettext("With a few determined moves you put out the fire in the %s.")
        user:tell({ kind = MsgType.info, text = string.format(text, name) })
      end,
    }
  else
    local starter = gapi.get_fire_starters(user, pos)[1]
    entries[#entries + 1] = {
      text = starter and locale.gettext("Start a fire")
        or locale.gettext("Start a fire… you'll need a fire source."),
      hotkey = "f",
      enable = starter ~= nil,
      run = function()
        if not starter then return end
        local text = locale.gettext("You attempt to start a fire with your %s…")
        user:tell({ text = string.format(text, starter:tname(1, true, 0)) })
        gapi.invoke_item(user, { item = starter, action = "firestarter", pos = pos })
      end,
    }
    if user:has_bionic(bionic_lighter) and user:enough_power_for(bionic_lighter) then
      entries[#entries + 1] = {
        text = locale.gettext("Use a CBM to start a fire"),
        hotkey = "b",
        run = function()
          if not map:add_field_at(pos, fire, 1, TimeDuration.from_turns(0)) then
            user:tell({ kind = MsgType.info, text = locale.gettext("You can't light a fire there.") })
            return
          end
          local cost = bionic_lighter:obj().power_activate:to_joule()
          user:mod_power_level(Energy.from_joule(-cost))
          user:mod_moves(-100)
        end,
      }
    end
  end
  if is_deployed(pos) then
    entries[#entries + 1] = {
      text = string.format(locale.gettext("Take down the %s"), name),
      hotkey = "t",
      run = function()
        local question = locale.gettext("Really take down the %s while it's on fire?")
        if burning and not gapi.query_yn(string.format(question, name)) then return end
        user:tell({ kind = MsgType.info, text = string.format(locale.gettext("You take down the %s."), name) })
        gapi.get_map():take_down_furniture(pos, pos)
      end,
    }
  end
  if not run_menu(locale.gettext("Select an action"), entries) then look(params) end
end

---@param pos TripointBubMs
---@param type ItypeId
---@return Item?
local find_item = function(pos, type)
  for _, item in ipairs(gapi.get_map():get_items_at(pos):items()) do
    if item:get_type() == type then return item end
  end
end

---The items of a type that lie near a tile, but not on it.
---@param pos TripointBubMs
---@param type ItypeId
---@return Item[] items
---@return integer charges
local find_nearby = function(pos, type)
  local found, charges = {}, 0
  for _, stack in ipairs(gapi.get_map():get_items_in_radius(pos, pickup_range)) do
    for _, item in ipairs(stack:items()) do
      if item:get_type() == type and item:bub_pos() ~= pos then
        found[#found + 1] = item
        charges = charges + item.charges
      end
    end
  end
  return found, charges
end

---The fuel that the player wants to change.
---@param furn FurnRaw
---@return ItypeId?
local choose_fuel = function(furn)
  local fuels, names = {}, {}
  for _, fuel in ipairs(furn:get_fuel_types()) do
    if fuel:str() ~= item_battery then
      fuels[#fuels + 1] = fuel
      names[#names + 1] = fuel:obj():get_name(1)
    end
  end
  if #fuels == 0 then
    gdebug.debugmsg(string.format("Furniture %s has no valid ammo to reload!", furn:name()))
    return nil
  end
  if #fuels == 1 then return fuels[1] end
  local index = pick(locale.gettext("What would you like to change?"), names)
  return index and fuels[index]
end

---@class FuelSource
---@field furniture string Name of the furniture.
---@field type ItypeId
---@field carried integer
---@field nearby integer
---@field room integer How many charges fit into the furniture.

---@param source FuelSource
---@return integer charges Not above 0 if the player cancels.
local ask_fuel_amount = function(source)
  local maximum = math.min(source.carried + source.nearby, source.room)
  local from = ""
  if source.carried > 0 and source.nearby > 0 then
    from =
      string.format(locale.gettext(" (%d in inventory, %d nearby)"), source.carried, source.nearby)
  elseif source.nearby > 0 then
    from = string.format(locale.gettext(" (%d nearby)"), source.nearby)
  end
  local input = PopupInputStr.new()
  --~ Loading fuel or other items into a piece of furniture.
  local title = locale.gettext("Put how much %1$s into the %2$s?%3$s")
  input:title(fill(title, source.type:obj():get_name(maximum), source.furniture, from))
  input:width(20)
  input:text(tostring(maximum))
  return math.min(input:query_int(), maximum)
end

---@param params ExamineParams
examine.reload_furniture = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local furn = map:get_furn_at(pos):obj()
  local fuel = choose_fuel(furn)
  if not fuel then return end

  local contents = locale.gettext("The %1$s contains %2$d %3$s.")
  local loaded = find_item(pos, fuel)
  if loaded and loaded.charges > 0 then
    local question = locale.gettext("The %1$s contains %2$d %3$s.  Unload?")
    local name = fuel:obj():get_name(loaded.charges)
    if gapi.query_yn(fill(question, furn:name(), loaded.charges, name)) then
      gapi.pick_up(loaded)
      return
    end
  end

  -- Every fuel in the furniture takes room, not just this one.
  local room = fuel:obj():charges_per_volume(map:get_items_at(pos):free_volume())
  if room <= 0 then return end
  local carried = user:charges_of(fuel)
  local piles, nearby = {}, 0
  if ground_fuels[fuel:str()] then
    piles, nearby = find_nearby(pos, fuel)
  end
  if carried + nearby == 0 then
    --~ Reloading or restocking a piece of furniture, for example a forge.
    local text = locale.gettext("You need some %1$s to reload this %2$s.")
    gapi.add_msg(MsgType.info, fill(text, fuel:obj():get_name(2), furn:name()))
    return
  end
  local amount = ask_fuel_amount({
    furniture = furn:name(),
    type = fuel,
    carried = carried,
    nearby = nearby,
    room = room,
  })
  if amount <= 0 then return end

  local from_user = math.min(amount, carried)
  if from_user > 0 then user:use_charges(fuel, from_user) end
  local missing = amount - from_user
  for _, pile in ipairs(piles) do
    if missing <= 0 then break end
    local taken = math.min(missing, pile.charges)
    gapi.split_item(pile, taken)
    missing = missing - taken
  end

  loaded = find_item(pos, fuel)
  if loaded then
    loaded.charges = loaded.charges + amount
  else
    map:add_item_unchecked(pos, gapi.create_item(fuel, amount))
    loaded = find_item(pos, fuel)
  end
  local charges = loaded and loaded.charges or 0
  --~ %1$s - furniture, %2$d - number, %3$s items.
  gapi.add_msg(fill(contents, furn:name(), charges, fuel:obj():get_name(charges)))
  gapi.add_msg(string.format(locale.gettext("You reload the %s."), furn:name()))
  user:mod_moves(-500)
end

---@param params ExamineParams
examine.translocator = function(params)
  local pos = params.pos
  if not gapi.knows_translocator(pos) then
    gapi.set_translocator_known(pos, true)
    gapi.add_msg(MsgType.info, locale.gettext("Translocator gate active."))
    return
  end
  local chosen = run_menu(locale.gettext("Do what with Translocator?"), {
    {
      text = locale.gettext("Visit another gate."),
      run = function() gapi.invoke_item(gapi.get_avatar(), { type = item_translocation_caster }) end,
    },
    {
      text = locale.gettext("Deactivate."),
      run = function()
        if gapi.query_yn(locale.gettext("Deactivate this Translocator?")) then
          gapi.set_translocator_known(pos, false)
        end
      end,
    },
  })
  if not chosen then gapi.add_msg(locale.gettext("Never mind.")) end
end

---Closing the portal wins the game.
---@param params ExamineParams
examine.dimensional_portal = function(params)
  local user, pos = params.user, params.pos
  local close = function()
    local to = TerId.new("t_thconc_floor")
    gapi.replace_terrain({ pos = pos, radius = 5, from = TerId.new("t_dimensional_portal"), to = to })
    gapi.win_game()
  end
  local never_mind = function() gapi.add_msg(MsgType.info, locale.gettext("Never mind.")) end
  local chosen = run_menu(locale.gettext("What to do with the portal:"), {
    {
      text = locale.gettext("Close from here"),
      desc = locale.gettext("Requires a nuclear explosive"),
      hotkey = "e",
      enable = user:has_item_with_flag(flag_closes_portal, false),
      run = function()
        local bomb = gapi.choose_item({
          title = locale.gettext("What to use to close the portal?"),
          ---@param item Item
          filter = function(item) return item:has_flag(flag_closes_portal) end,
        })
        if not bomb then return never_mind() end
        local text = locale.gettext("You throw the armed %s into the portal!")
        gapi.add_msg(MsgType.good, string.format(text, bomb:tname(1, true, 0)))
        bomb:detach()
        close()
      end,
    },
    {
      text = locale.gettext("Sacrifice yourself"),
      desc = locale.gettext("This will kill you, but close the portal"),
      hotkey = "Q",
      run = function()
        user:set_all_parts_hp_cur(0)
        close()
      end,
    },
  })
  if not chosen then never_mind() end
end

---@param link { linked: boolean, paused: boolean, dimension: string, target: TripointAbsMs }
---@return string
local describe_link = function(link)
  if not link.linked then return locale.gettext("Status: Unlinked") end
  local text = link.paused
      and locale.gettext("Status: PAUSED — insufficient power\nTarget: [%s] (%d,%d,%d)")
    or locale.gettext("Status: Active\nTarget: [%s] (%d,%d,%d)")
  local dimension = link.dimension ~= "" and link.dimension or locale.gettext("primary")
  return string.format(text, dimension, link.target.x, link.target.y, link.target.z)
end

---A power portal sends power to the one whose place is stored in a keycard.
---@param params ExamineParams
examine.power_portal = function(params)
  local user, pos = params.user, params.pos
  local link = gapi.get_power_link(pos)
  if not link then
    gapi.add_msg(
      MsgType.bad,
      locale.gettext("This doesn't seem to be a functioning power portal.")
    )
    return
  end
  local here = gapi.bub_to_abs(pos)
  local dimension = gapi.get_map():get_bound_dimension()
  local card = user:items_with(function(item) return item:get_type() == item_portal_key end)[1]
  ---@param text string
  local info = function(text) gapi.add_msg(MsgType.info, text) end

  run_menu(describe_link(link), {
    {
      text = locale.gettext("Attune keycard to this portal"),
      desc = locale.gettext(
        "Stores this portal's location in the keycard.  Overwrites any existing attunement."
      ),
      hotkey = "a",
      enable = card ~= nil,
      run = function()
        if not card then return end
        card:set_var_str("portal_target_dim", dimension)
        card:set_var_tri("portal_target_pos", here:raw())
        info(locale.gettext("You attune the keycard to this power portal."))
      end,
    },
    {
      text = locale.gettext("Link portal using keycard"),
      desc = locale.gettext("Establishes a power bridge to the portal stored in the keycard."),
      hotkey = "l",
      enable = card ~= nil and card:has_var("portal_target_dim") and not link.linked,
      run = function()
        if not card then return end
        local target_dimension = card:get_var_str("portal_target_dim", "")
        local target = TripointAbsMs.new(card:get_var_tri("portal_target_pos", Tripoint.new(0, 0, 0)))
        if target == here and target_dimension == dimension then
          gapi.add_msg(MsgType.bad, locale.gettext("You can't link a portal to itself."))
          return
        end
        gapi.connect_power_link(pos, { target = target, dimension = target_dimension })
        info(locale.gettext("Power link established."))
      end,
    },
    {
      text = locale.gettext("Resume link"),
      desc = locale.gettext(
        "Restarts power transfer.  Both sides need enough power to pay upkeep."
      ),
      hotkey = "r",
      enable = link.linked and link.paused,
      run = function()
        gapi.set_power_link_paused(pos, false)
        info(locale.gettext("Power link resumed."))
      end,
    },
    {
      text = locale.gettext("Pause link"),
      desc = locale.gettext("Suspends power transfer without severing the connection."),
      hotkey = "p",
      enable = link.linked and not link.paused,
      run = function()
        gapi.set_power_link_paused(pos, true)
        info(locale.gettext("Power link paused."))
      end,
    },
    {
      text = locale.gettext("Unlink portal"),
      desc = locale.gettext("Severs the connection permanently.  Both portals revert to unlinked."),
      hotkey = "u",
      enable = link.linked,
      run = function()
        gapi.cut_power_link(pos)
        info(locale.gettext("Power link severed."))
      end,
    },
  })
end

---The ids in a furniture variable that holds a JSON list of them.
---@param pos TripointBubMs
---@param key string
---@return table<string, boolean>
local id_set = function(pos, key)
  local ids = {}
  for id in gapi.get_map():get_furn_var_at(pos, key):gmatch('"([^"]+)"') do
    ids[id] = true
  end
  return ids
end

---The learned recipes that this cooker can make.
---@param pos TripointBubMs
---@return RecipeId[]
local cooker_recipes = function(pos)
  local categories, ids = id_set(pos, "CATEGORYIDS"), id_set(pos, "RECIPEIDS")
  local found = {}
  for _, recipe in ipairs(gapi.get_learned_recipes()) do
    if categories[recipe:obj().subcategory] or ids[recipe:str()] then found[#found + 1] = recipe end
  end
  return found
end

---Lets the player choose a recipe and how many batches of it to cook.
---@param params ExamineParams
---@param at_hand Inventory
---@return CookingJob?
local choose_job = function(params, at_hand)
  local user, pos = params.user, params.pos
  local recipes = cooker_recipes(pos)
  ---@param opts { menu: UiList, job: CookingJob, text: string, name: any }
  local add_job = function(opts)
    local job = opts.job
    local cost = cooker.job_cost(job)
    opts.menu:add_choice({
      text = string.format(opts.text, opts.name, cost.charges),
      enable = gapi.can_make_recipe({ recipe = job.recipe, inventory = at_hand, batch = job.batch }),
    })
  end

  local dishes = UiList.new()
  dishes:text(locale.gettext("Choose desired recipe:"))
  for _, recipe in ipairs(recipes) do
    add_job({
      menu = dishes,
      job = { pos = pos, recipe = recipe, batch = 1 },
      text = locale.gettext("%s (%1.f charges)"),
      name = recipe:obj():result_name(false),
    })
  end
  local choice = dishes:query()
  if choice == menu_without_entries and user:is_avatar() then
    local text = locale.gettext("You don't know of anything you could craft with this.")
    gapi.add_msg(MsgType.warning, text)
  end
  local recipe = recipes[choice + 1]
  if not recipe then return nil end

  local batches = UiList.new()
  batches:text(locale.gettext("Choose batch count:"))
  for batch = 1, maximum_batches do
    add_job({
      menu = batches,
      job = { pos = pos, recipe = recipe, batch = batch },
      text = locale.gettext("%s batches (%1.f charges)"),
      name = batch,
    })
  end
  local batch = batches:query() + 1
  if batch < 1 then return nil end
  return { pos = pos, recipe = recipe, batch = batch }
end

---@param params ExamineParams
local start_cooking = function(params)
  local user, pos = params.user, params.pos
  local furn = gapi.get_map():get_furn_at(pos):obj()
  local at_hand = gapi.get_crafting_inventory_with(gapi.get_avatar(), furn:int_id())
  local job = choose_job(params, at_hand)
  if not job then return end

  local charges = cooker.job_cost(job).charges
  if cooker.grid_at(pos):get_resource() < charges then
    if user:is_avatar() then
      local text = locale.gettext("The %s needs %d charges to create this.")
      gapi.add_msg(MsgType.warning, string.format(text, furn:name(), charges))
    end
    return
  end
  local use = { recipe = job.recipe, inventory = at_hand, batch = job.batch }
  if not gapi.use_recipe_components(user, use) then return end
  -- The grid was checked before the components were used, so this cannot fail.
  cooker.start_job(job)
  if user:is_avatar() then
    gapi.add_msg(MsgType.good, string.format(locale.gettext("The %s begins to hum."), furn:name()))
  end
end

---@param params ExamineParams
local take_dish = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local count = math.floor(cooker.number_var(pos, "BATCHCOUNT"))
  local dish = gapi.create_item(ItypeId.new(map:get_furn_var_at(pos, "RESULT")), math.max(1, count))
  local name = dish:tname(dish.charges, false, 0)
  if dish:is_liquid() then
    local recipe = RecipeId.new(map:get_furn_var_at(pos, "RECIPE"))
    if not gapi.has_containers_for_recipe(user, recipe) then
      local text = locale.gettext("You don't have a suitable container to store your %s.")
      user:tell({ kind = MsgType.info, text = string.format(text, name) })
      return
    end
    gapi.handle_all_liquid(dish, pickup_range)
  else
    user:add_item(dish)
  end
  cooker.end_job(pos)
  if user:is_avatar() then
    local text = locale.gettext("You got the %s from the %s.")
    gapi.add_msg(MsgType.good, string.format(text, name, map:furn_name_at(pos)))
  end
end

---@param params ExamineParams
examine.multicooker = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  gapi.add_default_furn_vars(pos)
  ---@type ExamineMenuEntry
  local entry
  if map:get_furn_var_at(pos, "ACTIVE") == "true" then
    if map:has_furn_var_at(pos, "STARTTIME") and cooker.seconds_left(pos) > 0 then
      entry = {
        text = locale.gettext("Stop crafting"),
        hotkey = "s",
        run = function()
          if gapi.query_yn(locale.gettext("Really stop?")) then cooker.end_job(pos) end
        end,
      }
    else
      entry = {
        text = locale.gettext("Remove Product"),
        hotkey = "t",
        run = function() take_dish(params) end,
      }
    end
  else
    if cooker.grid_at(pos):get_resource() < cooker.number_var(pos, "CHARGE_START") then
      user:tell({ text = locale.gettext("Batteries are low.") })
      return
    end
    entry = {
      text = locale.gettext("Start crafting "),
      hotkey = "s",
      run = function() start_cooking(params) end,
    }
  end
  run_menu(locale.gettext("Choose option:"), { entry })
end

return examine
