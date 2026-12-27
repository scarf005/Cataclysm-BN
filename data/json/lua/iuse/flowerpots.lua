-- Portable planters keep the planting date across stage changes and saves.
local read = require("lua/iuse/read_options")
local fill = require("lua/iuse/helpers").fill
local survival = SkillId.new("survival")
local fertilizer = ItypeId.new("fertilizer")
local hour = TimeDuration.from_hours(1):to_turns()

---@class PlanterOptions
---@field stages string[]
---@field terrain string[]
---@field seeds_per_use { min: integer, max: integer }
---@field fert_per_use { min: integer, max: integer }
---@field growth_rate number
---@field fert_boost number
---@field harvest_mult number

---@class Crop
---@field seed ItypeId
---@field seeds integer
---@field fert integer
---@field progress number
---@field remaining integer
---@field stage integer Index in stages, starting at 2 for a seed.

---@param value integer|integer[]
---@return { min: integer, max: integer }
local limits = function(value)
  if type(value) == "number" then return { min = value, max = value } end
  return { min = assert(value[1]), max = assert(value[2]) }
end

---@param given table
---@return PlanterOptions
local read_planter = function(given)
  local options = read.with_defaults(given, {
    stages = {}, terrain = { "PLANTABLE" }, growth_rate = 1, fert_boost = 1.5, harvest_mult = 1,
  })
  options.seeds_per_use = limits(given.seeds_per_use or 1)
  options.fert_per_use = limits(given.fert_per_use or { 0, 1 })
  return options --[[@as PlanterOptions]]
end

---@param options PlanterOptions
---@param seed ItypeId
local accepts = function(options, seed)
  local required = seed:obj():slot_seed().required_terrain_flag
  for _, flag in ipairs(options.terrain) do
    if required == flag then return true end
  end
  return false
end

local now = function() return gapi.current_turn():to_turn() end

---@param options PlanterOptions
---@param fert integer
local rate = function(options, fert) return options.growth_rate + fert * options.fert_boost end

---@param pot Item
---@param options PlanterOptions
---@return Crop?
local crop_of = function(pot, options)
  local seed = ItypeId.new(pot:get_var_str("flowerpot_seed", ""))
  if not seed:is_valid() or not seed:obj():slot_seed() then return nil end
  local fert = math.floor(pot:get_var_num("flowerpot_fert_amt", 1))
  local duration = seed:obj():slot_seed():growth_duration(rate(options, fert)):to_turns()
  if duration <= 0 then return nil end
  local age = now() - math.floor(pot:get_var_num("flowerpot_date", now()))
  return {
    seed = seed,
    seeds = math.floor(pot:get_var_num("flowerpot_seed_amt", 1)),
    fert = fert,
    progress = age / duration,
    remaining = duration - age,
    stage = 2 + math.max(0, math.min(3, math.floor(age * 3 / duration))),
  }
end

---Changing the growth rate preserves the fraction of the growing season already spent.
---@param pot Item
---@param crop { options: PlanterOptions, seed: ItypeId, seeds: integer, fert: integer, progress: number, transplanted: boolean? }
local plant = function(pot, crop)
  local duration = crop.seed:obj():slot_seed():growth_duration(rate(crop.options, crop.fert)):to_turns()
  local age = math.floor(duration * crop.progress)
  -- Transplants inherit an item birthday, which cannot precede turn zero.
  if crop.transplanted then age = math.min(age, now() - gapi.turn_zero():to_turn()) end
  local date = now() - age
  pot:set_var_str("flowerpot_seed", crop.seed:str())
  pot:set_var_str("flowerpot_date", tostring(date))
  pot:set_var_str("flowerpot_seed_amt", tostring(crop.seeds))
  pot:set_var_str("flowerpot_fert_amt", tostring(crop.fert))
  return age
end

---@param pot Item
---@param options PlanterOptions
local empty = function(pot, options)
  for _, key in ipairs({ "flowerpot_seed", "flowerpot_date", "flowerpot_fert_amt", "flowerpot_seed_amt", "item_label" }) do
    pot:erase_var(key)
  end
  pot:set_counter(0)
  pot:convert(ItypeId.new(assert(options.stages[1])))
  pot:deactivate()
end

---@param pot Item
---@param options PlanterOptions
local update = function(pot, options)
  local crop = crop_of(pot, options)
  if not crop then return empty(pot, options) end
  pot:convert(ItypeId.new(assert(options.stages[crop.stage])))
  local name = ItypeId.new(assert(options.stages[1])):obj():get_name(1)
  pot:set_var_str("item_label", ("%s (%s)"):format(name, crop.seed:obj():slot_seed():get_plant_name(1)))
  if crop.stage == 5 then
    pot:deactivate()
    pot:set_counter(0)
  else
    pot:activate()
    pot:set_counter(math.min(crop.remaining, hour))
  end
end

---@param params ItemUseParams
local sow = function(params)
  local user, pot, options = params.user, params.item, params.options --[[@as PlanterOptions]]
  ---@param item Item
  local function suitable(item) return item:is_seed() and accepts(options, item:get_type()) end
  local seeds = user:items_with(suitable)
  if #seeds == 0 then
    gapi.add_msg(locale.gettext("You don't have seeds to plant in this."))
    return 0
  end
  local seed = gapi.choose_seed(seeds, options.seeds_per_use.min)
  if not seed then
    gapi.add_msg(locale.gettext("You saved your seeds for later."))
    return 0
  end
  local fert = math.min(pot.charges, options.fert_per_use.max)
  local count = 0
  for _, part in ipairs(user:use_charges(seed, options.seeds_per_use.max)) do
    count = count + (part:is_stackable() and part.charges or 1)
  end
  plant(pot, { options = options, seed = seed, seeds = count, fert = fert, progress = 0 })
  update(pot, options)
  return fert
end

---@param params ItemUseParams
---@param crop Crop
local harvest = function(params, crop)
  local user, options = params.user, params.options --[[@as PlanterOptions]]
  empty(params.item, options)
  local skill = user:get_skill_level(survival)
  local maximum = gapi.get_option_int("MAX_HARVEST_COUNT")
  local practice = 0
  for _ = 1, crop.seeds do
    local fruit = math.floor(gapi.rng_float(skill / 2, skill) * options.harvest_mult)
    fruit = math.max(1, math.min(maximum, fruit))
    local seeds = math.max(1, gapi.rng(fruit // 4, fruit // 2))
    practice = practice + fruit
    user:drop_harvest({ seed = crop.seed, fruit_count = fruit, seed_count = seeds })
  end
  user:mod_moves(-100 * math.floor(10 * options.harvest_mult))
  user:practice(survival, gapi.rng(1, practice), 99, false)
end

---@param params ItemInfoParams
---@return ItemInfoLine[]
local describe = function(params)
  local pot, options = params.item, params.options --[[@as PlanterOptions]]
  local crop = crop_of(pot, options)
  if not crop then return {} end
  local stages = { locale.gettext("seed"), locale.gettext("seedling"), locale.gettext("mature"), locale.gettext("harvest") }
  local lines = {} ---@type ItemInfoLine[]
  ---@param text string
  local add = function(text) table.insert(lines, { category = "TOOL", text = text }) end
  add(fill(locale.gettext("<bold>Growing</bold>: %s"), crop.seed:obj():slot_seed():get_plant_name(1)))
  add(fill(locale.gettext("<bold>Stage</bold>: %s"), assert(stages[crop.stage - 1])))
  if pot:is_active() then
    add(fill(locale.gettext("<bold>Progress</bold>: %d%%"), math.floor(100 * crop.progress)))
    add(fill(locale.gettext("<bold>Harvestable in</bold>: %s"), TimeDuration.from_turns(crop.remaining):to_approx_string()))
  end
  add(fill(locale.gettext("<bold>Seeds</bold>: %d/%d"), math.floor(crop.seeds), options.seeds_per_use.max))
  add(fill(locale.gettext("<bold>Fertilizer</bold>: %d/%d"), math.floor(crop.fert), options.fert_per_use.max))
  add(fill(locale.gettext("<bold>Growth</bold>: %d%%"), math.floor(rate(options, crop.fert) * 100)))
  add(fill(locale.gettext("<bold>Yield</bold>: %d%%"), math.floor(options.harvest_mult * 100)))
  return lines
end

---@type IuseFunctionTable
local planter = {
  read = read_planter,
  ---@param params ItemCheckParams
  check = function(params)
    local stages = params.options.stages
    if #stages ~= 5 then return "expected five planter stages" end
    for _, id in ipairs(stages) do
      if not ItypeId.new(id):is_valid() then return "unknown planter stage " .. id end
    end
  end,
  ---@param params ItemUseParams
  can_use = function(params)
    local pot, options = params.item, params.options --[[@as PlanterOptions]]
    local crop = crop_of(pot, options)
    if crop then
      if crop.stage == 5 then return true end
      if crop.fert >= options.fert_per_use.max then return false, locale.gettext("You need to wait for it to grow.") end
      if pot.charges > 0 then return true end
    else
      if #params.user:items_with(Item.is_seed) == 0 then return false, locale.gettext("You have no seeds to plant.") end
      if pot.charges >= options.fert_per_use.min then return true end
    end
    return false, locale.gettext("You don't have enough fertilizer.")
  end,
  info = describe,
  ---@param params ItemUseParams
  use = function(params)
    local pot, options = params.item, params.options --[[@as PlanterOptions]]
    local crop = crop_of(pot, options)
    if not crop then return sow(params) end
    if crop.stage == 5 then
      harvest(params, crop)
      return 0
    end
    local added = math.min(pot.charges, options.fert_per_use.max - crop.fert)
    plant(pot, { options = options, seed = crop.seed, seeds = crop.seeds, fert = crop.fert + added, progress = crop.progress })
    return added
  end,
  ---@param params ItemUseParams
  on_tick = function(params)
    if params.item:get_counter() == 0 then update(params.item, params.options) end
  end,
}

---@param item Item
---@return PlanterOptions?
local planter_options = function(item)
  return item:get_type():obj():get_use_options("flowerpot_plant") --[[@as PlanterOptions?]]
end

---@param item Item
local is_empty = function(item)
  local options = planter_options(item)
  return options ~= nil and crop_of(item, options) == nil
end

---@param pos TripointBubMs
local pots_at = function(pos)
  local pots = {} ---@type Item[]
  for _, item in ipairs(gapi.get_map():get_items_at(pos):items()) do
    if is_empty(item) then table.insert(pots, item) end
  end
  return pots
end

---@param pos TripointBubMs
local has_pot_near = function(pos)
  for _, tile in ipairs(gapi.get_map():points_in_radius(pos, 1)) do
    if #pots_at(tile) > 0 then return true end
  end
  return false
end

---@param user Character
---@return Item?
local choose_pot = function(user)
  local here = user:get_pos_ms()
  local carried = user:items_with(is_empty)
  local pos = here
  if has_pot_near(here) then
    ---@param tile TripointBubMs
    local available = function(tile) return #pots_at(tile) > 0 or (tile == here and #carried > 0) end
    local chosen = gapi.choose_adjacent_highlight(locale.gettext("Which planter?"), locale.gettext("Never mind."), available)
    if not chosen then return nil end
    pos = chosen
  end
  local choices = pots_at(pos)
  if pos == here then
    for _, pot in ipairs(carried) do
      table.insert(choices, pot)
    end
  end
  if #choices <= 1 then return choices[1] end
  local menu = UiList.new()
  for _, pot in ipairs(choices) do
    menu:add_choice({ text = pot:display_name(1) })
  end
  return choices[menu:query() + 1]
end

---A partial transplant shares the fertilizer with the seeds that stay on the tile.
---@param user Character
---@param source { pos: TripointBubMs, pot: Item, seed: Item }
local transplant = function(user, source)
  local map, pos, pot = gapi.get_map(), source.pos, source.pot
  local options = assert(planter_options(pot))
  local seed = source.seed:get_type()
  if not accepts(options, seed) then
    gapi.add_msg(locale.gettext("You can't collect that into this planter."))
    return
  end
  local furniture = map:get_furn_at(pos):obj()
  local base = furniture:get_plant_base()
  if not base then return gdebug.debugmsg("Invalid plant_data") end
  local duration = seed:obj():slot_seed():growth_duration(1):to_turns()
  local progress = source.seed:age():to_turns() / math.floor(duration * furniture:plant_growth_multiplier())
  local split_source = source.seed:is_stackable() and source.seed.charges > options.seeds_per_use.max
  local seeds, fert = 0, 0
  local remaining = false
  for _, part in ipairs(map:get_items_at(pos):items()) do
    if part:get_type() == seed then
      local count = part:is_stackable() and part.charges or 1
      local take = math.min(count, options.seeds_per_use.max - seeds)
      if take < count then remaining = true end
      if take > 0 then
        gapi.split_item(part, take)
        seeds = seeds + take
      end
    elseif part:get_type() == fertilizer then
      fert = math.min(fert + part.charges, options.fert_per_use.max)
    end
  end
  if not remaining then
    map:set_furn_at(pos, base:int_id())
    for _, part in ipairs(map:get_items_at(pos):items()) do
      if part:get_type() == fertilizer then map:remove_item_at(pos, part) end
    end
  end
  -- The original action costs 30 moves.
  user:mod_moves(-30)
  local age = plant(pot, { options = options, seed = seed, seeds = seeds, fert = fert, progress = progress, transplanted = true })
  -- The original stack shares the adjusted birthday when it was split.
  if split_source then source.seed:set_age(TimeDuration.from_turns(age)) end
  update(pot, options)
end

---@type IuseFunctionTable
local collect = {
  ---@param params ItemUseParams
  can_use = function(params)
    local map = gapi.get_map()
    for _, pos in ipairs(map:points_in_radius(params.pos, 1)) do
      if map:get_furn_at(pos):obj():has_flag("PLANT") then
        return #params.user:items_with(is_empty) > 0 or has_pot_near(params.pos)
      end
    end
    return false
  end,
  ---@param params ItemUseParams
  use = function(params)
    local map = gapi.get_map()
    ---@param pos TripointBubMs
    local planted = function(pos) return map:has_flag_at("PLANT", pos) end
    local pos = gapi.choose_adjacent_highlight(locale.gettext("Transplant what?"),
      locale.gettext("There is nothing that can be collected nearby."), planted)
    if not pos then return 0 end
    local pot = choose_pot(params.user)
    if not pot then return 0 end
    for _, seed in ipairs(map:get_items_at(pos):items()) do
      if seed:is_seed() then
        transplant(params.user, { pos = pos, pot = pot, seed = seed })
        return 0
      end
    end
    gdebug.debugmsg("Missing seed")
    return 0
  end,
}

collect.on_tick = collect.use

return { flowerpot_plant = planter, flowerpot_collect = collect }
