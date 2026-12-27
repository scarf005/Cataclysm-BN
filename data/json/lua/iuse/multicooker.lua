-- Battery-powered cookers store the ingredients as components until the job ends.
local cooker = require("lua/multicooker")
local read = require("lua/iuse/read_options")
local helpers = require("lua/iuse/helpers")
local fill = helpers.fill
local hallu_cooker = MonsterTypeId.new("mon_hallu_multicooker")
local minute = TimeDuration.from_minutes(1)
local moves_per_minute = 6000

---@class CookerOptions
---@field do_hallu boolean
---@field charges_to_start integer
---@field charges_per_minute number
---@field time_mult number
---@field recipes table<string, boolean>
---@field subcategories table<string, boolean>
---@field temporary_tools ItypeId[]

---@param names string[]
local id_set = function(names)
  local ids = {}
  for _, name in ipairs(names) do
    ids[name] = true
  end
  return ids
end

---@param given table
---@return CookerOptions
local read_cooker = function(given)
  local options = read.with_defaults(given, {
    do_hallu = false, charges_to_start = 0, charges_per_minute = 0, time_mult = 1,
    recipes = {}, subcategories = {}, temporary_tools = {},
  })
  options.recipes = id_set(options.recipes)
  options.subcategories = id_set(options.subcategories)
  local tools = {}
  for _, id in ipairs(options.temporary_tools) do
    table.insert(tools, ItypeId.new(id))
  end
  options.temporary_tools = tools
  return options --[[@as CookerOptions]]
end

---@param user Character
local hallucinate = function(user)
  user:mod_moves(-200)
  local roll = gapi.rng(1, 7)
  if roll == 7 then return false end
  if roll == 1 then
    gapi.add_msg(MsgType.info, locale.gettext("And when you gaze long into a screen, the screen also gazes into you."))
  elseif roll == 2 then
    gapi.add_msg(MsgType.bad, locale.gettext("The multi-cooker boiled your head!"))
  elseif roll == 3 then
    gapi.add_msg(MsgType.info, locale.gettext("The characters on the screen display an obscene joke.  Strange humor."))
  elseif roll == 4 then
    --~ Single spacing and lowercase convey hurried speech.
    gapi.add_msg(MsgType.warning, locale.gettext("Are you sure?!  the multi-cooker wants to poison your food!"))
  elseif roll == 5 then
    gapi.add_msg(MsgType.info, locale.gettext("The multi-cooker argues with you about the taste preferences.  You don't want to deal with it."))
  elseif not helpers.one_in(5) then
    gapi.add_msg(MsgType.warning, locale.gettext("The multi-cooker runs away!"))
    local monster = gapi.place_critter_around(hallu_cooker, user:get_pos_ms(), 1)
    if monster then
      monster.hallucination = true
      monster:add_effect(EffectTypeId.new("run"), TimeDuration.from_turns(100), nil, nil)
    end
  else
    user:tell({ kind = MsgType.info, text = locale.gettext("You're surrounded by aggressive multi-cookers!") })
    for _, tile in ipairs(gapi.get_map():points_in_radius(user:get_pos_ms(), 1)) do
      local monster = gapi.place_critter_at(hallu_cooker, tile)
      if monster then monster.hallucination = true end
    end
  end
  return true
end

---@param params ItemUseParams
local stop = function(params)
  local item = params.item
  for _, part in ipairs(gapi.take_components(item)) do
    gapi.get_map():add_item(params.pos, part)
  end
  item:deactivate()
  for _, key in ipairs({ "RESULT", "COOKTIME", "BATCHCOUNT", "RECIPE" }) do
    item:erase_var(key)
  end
end

---@param params ItemUseParams
local cook = function(params)
  local item = params.item
  local charges = math.floor(params.options.charges_per_minute)
  if not item:units_sufficient(params.user, charges) then return stop(params) end
  -- Saves measure COOKTIME in moves and BATCHCOUNT in units of the finished product.
  local left = math.floor(item:get_var_num("COOKTIME", -1)) - 100
  local result = item:get_var_str("RESULT", "")
  if left > 0 or result == "" then
    if gapi.once_every(minute) then item:ammo_consume(charges, params.pos) end
    item:set_var_str("COOKTIME", tostring(left))
    return
  end
  item:deactivate()
  item:erase_var("COOKTIME")
  item:put_in(gapi.craft_from_components(item, {
    result = ItypeId.new(result), count = math.floor(item:get_var_num("BATCHCOUNT", 1)),
  }))
  -- Keep RECIPE for the container check when the player takes a liquid.
  item:erase_var("BATCHCOUNT")
  item:erase_var("RESULT")
  gapi.sound({ pos = params.pos, volume = "50 dB", category = "alarm", text = locale.gettext("ding!"), id = "misc", variant = "ding" })
end

---@param params ItemUseParams
---@param dish Item
local take = function(params, dish)
  local user, item = params.user, params.item
  local name = dish:tname(dish.charges, false, 0)
  if dish:is_liquid() then
    if not gapi.has_containers_for_recipe(user, RecipeId.new(item:get_var_str("RECIPE", ""))) then
      user:tell({ kind = MsgType.info, text = fill(locale.gettext("You don't have a suitable container to store your %s."), name) })
      return
    end
    gapi.handle_all_liquid(dish:detach(), gapi.get_option_int("PICKUP_RANGE"))
  else
    user:add_item(dish:detach())
  end
  item:erase_var("RECIPE")
  user:tell({ kind = MsgType.good, text = fill(locale.gettext("You got the %s from the %s."), name, item:full_name()) })
end

---@param params ItemUseParams
local start = function(params)
  local user, item, options = params.user, params.item, params.options --[[@as CookerOptions]]
  local inventory = gapi.get_crafting_inventory_with_tools(gapi.get_avatar(), options.temporary_tools)
  ---@param job CookingJob
  ---@param preview boolean
  local cost = function(job, preview)
    local recipe = job.recipe:obj()
    local moves = preview and recipe.time or recipe:batch_moves(job.batch)
    return moves * options.time_mult / moves_per_minute * options.charges_per_minute + options.charges_to_start
  end
  local job = cooker.choose_job({
    user = user, pos = params.pos, inventory = inventory,
    categories = options.subcategories, recipes = options.recipes, cost = cost,
  })
  if not job then return 0 end
  local recipe = job.recipe:obj()
  local moves = math.floor(recipe:batch_moves(job.batch) * options.time_mult)
  -- Only complete minutes count toward the charge check.
  local charges = math.floor(moves // moves_per_minute * options.charges_per_minute + options.charges_to_start)
  if item:ammo_remaining() < charges then
    local text = locale.gettext("The %s needs %d charges to create this.")
    user:tell({ kind = MsgType.warning, text = fill(text, item:full_name(), charges) })
    return 0
  end
  if not gapi.use_recipe_components(user, { recipe = job.recipe, inventory = inventory, batch = job.batch, store_in = item }) then return 0 end
  item:set_var_str("RECIPE", job.recipe:str())
  item:set_var_str("RESULT", recipe:result():str())
  item:set_var_str("COOKTIME", tostring(moves))
  item:set_var_str("BATCHCOUNT", tostring(recipe:makes_amount() * job.batch))
  user:tell({ kind = MsgType.good, text = fill(locale.gettext("The %s begins to hum."), item:full_name()) })
  item:activate()
  return options.charges_to_start
end

---@param item Item
---@return Item?
local product = function(item)
  for _, part in ipairs(item:get_contents()) do
    if not part:is_toolmod() and not part:is_magazine() then return part end
  end
end

---@param params ItemUseParams
local use = function(params)
  local user, item = params.user, params.item
  if user:is_kept_by_diving() then return 0 end
  if params.options.do_hallu and (user:has_effect(EffectTypeId.new("hallu")) or user:has_effect(EffectTypeId.new("visuals"))) and hallucinate(user) then return 0 end
  local dish = product(item)
  local menu = UiList.new()
  menu:text(locale.gettext("Choose option:"))
  if item:is_active() then
    menu:add_choice({ hotkey = "s", text = locale.gettext("Stop crafting") })
  elseif dish then
    menu:add_choice({ hotkey = "t", text = locale.gettext("Remove Product") })
  elseif item:ammo_remaining() < params.options.charges_to_start then
    user:tell({ text = locale.gettext("Batteries are low.") })
    return 0
  else
    menu:add_choice({ hotkey = "s", text = locale.gettext("Start crafting ") })
  end
  if menu:query() < 0 then return 0 end
  if item:is_active() then
    if gapi.query_yn(locale.gettext("Really stop?")) then stop(params) end
  elseif dish then
    take(params, dish)
  else
    return start(params)
  end
  return 0
end

return { multicooker = { read = read_cooker, use = use, on_tick = cook } }
