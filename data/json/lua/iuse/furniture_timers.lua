-- What happens when the timer item in a machine runs out. The item names one of these in `countdown_action`.

local flag_cooked = JsonFlagId.new("COOKED")
local flag_nutrient_override = JsonFlagId.new("NUTRIENT_OVERRIDE")
local flag_processing = JsonFlagId.new("PROCESSING")
local flag_smokable = JsonFlagId.new("SMOKABLE")
local fault_nonsterile = FaultId.new("fault_bionic_nonsterile")
local item_womb = ItypeId.new("embryo_empty")
local item_embryo = ItypeId.new("embryo")

local process_time = TimeDuration.from_hours(6)

---What a machine that is done turns into.
local idle_of = {
  f_smoking_rack_active = "f_smoking_rack",
  f_metal_smoking_rack_active = "f_metal_smoking_rack",
  f_wind_mill_active = "f_wind_mill",
  f_water_mill_active = "f_water_mill",
  f_cloning_vat_active = "f_cloning_vat",
}

---@class TimerParams
---@field item Item The timer.
---@field pos TripointBubMs

---Stops the machine on a tile. Returns false if none works there.
---@param pos TripointBubMs
---@return boolean
local stop = function(pos)
  local map = gapi.get_map()
  local idle = idle_of[map:get_furn_at(pos):str_id():str()]
  if idle then map:set_furn_at(pos, FurnId.new(idle):int_id()) end
  return idle ~= nil
end

---@class ProcessOptions
---@field take fun(): Item Takes the raw item out of the machine.
---@field age TimeDuration The time since the work was done, which the product is as old as.

---Replaces the food in a machine by what `process` makes of it.
---@param process fun(raw: Item, opts: ProcessOptions): Item?
---@return fun(params: TimerParams): integer
local finish_food = function(process)
  return function(params)
    local pos = params.pos
    if not stop(pos) then return 0 end
    local map = gapi.get_map()
    local products = {}
    for _, raw in ipairs(map:get_items_at(pos):items()) do
      local take = function() return map:detach_item_at(pos, raw) end
      local product = process(raw, { take = take, age = params.item:age() - process_time })
      if product then table.insert(products, product) end
    end
    for _, product in ipairs(products) do
      map:add_item_unchecked(pos, product)
    end
    return 0
  end
end

local timers = {}

timers.SMOKER_FINISH = finish_food(function(raw, opts)
  local comestible = raw:get_type():obj():slot_comestible()
  if not raw:has_flag(flag_smokable) or not comestible then return nil end
  if comestible.smoking_result:str() == "" then
    raw:unset_flag(flag_processing)
    return nil
  end
  raw:skip_rotting(process_time)
  local product = gapi.create_old_item({ type = comestible.smoking_result, age = opts.age, charges = raw.charges })
  product:inherit_from(raw)
  local part = opts.take()
  if product:has_flag(flag_nutrient_override) then return product end
  -- An item that cooks like another one counts as that one in the product.
  if comestible.cooks_like:str() ~= "" then
    part = gapi.create_old_item({ type = comestible.cooks_like, age = part:age(), charges = 1 })
  end
  -- Smoking is always 1:1, so these must be equal for the right calories and vitamins.
  product.recipe_charges = part.charges
  product:add_component(part)
  product:set_flag_recursive(flag_cooked)
  return product
end)

timers.MILL_FINISH = finish_food(function(raw, opts)
  local milling = raw:get_type():obj():slot_milling()
  if not milling then return nil end
  raw:skip_rotting(process_time)
  local count = raw:is_stackable() and raw.charges or 1
  local product =
    gapi.create_old_item({ type = milling.converts_into, age = opts.age, charges = count * milling.conversion_rate })
  product:inherit_from(raw)
  product.recipe_charges = product.charges
  product:add_component(opts.take())
  return product
end)

---The name that a monster of this kind has, unless the sample is from a pet with its own name.
---@param id string
---@param name string
---@return string
local specimen_name = function(id, name)
  local kind = MonsterTypeId.new(id)
  if kind:is_null() or not kind:is_valid() or name:find(": ", 1, true) then return name end
  return kind:obj():nname(1)
end

---@param params TimerParams
---@return integer
timers.CLONING_VAT_FINISH = function(params)
  local pos = params.pos
  if not stop(pos) then return 0 end
  local map = gapi.get_map()
  -- Now and then the clone does not live.
  local dead = gapi.rng(1, 100) < 10
  if dead then
    local womb = gapi.create_item(item_womb, -1)
    womb:add_fault(fault_nonsterile)
    map:add_item_unchecked(pos, womb)
    local remains = assert(({ "arm", "leg", "fetus" })[gapi.rng(1, 3)])
    map:add_item_unchecked(pos, gapi.create_item(ItypeId.new(remains), -1))
  else
    local id = params.item:get_var_str("specimen_sample", "")
    local embryo = gapi.create_item(item_embryo, -1)
    embryo:set_var_str("place_monster_override", id)
    local name = specimen_name(id, params.item:get_var_str("specimen_name", ""))
    embryo:set_var_str("place_monster_override_name", name)
    map:add_item_unchecked(pos, embryo)
  end
  gapi.sound({
    pos = pos,
    volume = "50 dB",
    category = "alarm",
    text = dead and locale.gettext("beep!") or locale.gettext("ding!"),
    id = "misc",
    variant = dead and "beep" or "ding",
  })
  return 0
end

return timers
