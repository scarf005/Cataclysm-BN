local helpers = require("lua/iuse/helpers")
local read = require("lua/iuse/read_options")
local fill = helpers.fill
local handling_cost = 100

---@param user Character
local function cancel(user) user:tell({ text = locale.gettext("Never mind.") }) end

---@param params ItemUseParams
---@param name string
local function wielded(params, name)
  if not params.user:is_wielding(params.item) then return false end
  params.user:tell({ text = fill(locale.gettext("You need to unwield your %s before using it."), name) })
  return true
end

---@param params ItemUseParams
local function use_holster(params)
  local user, item, opts = params.user, params.item, params.options
  if wielded(params, item:full_name()) then return 0 end
  local contents = item:get_contents()
  local can_store = #contents < opts.multi
  local index = can_store and 0 or 1
  if #contents + (can_store and 1 or 0) > 1 then
    local menu = UiList.new()
    menu:text(fill(locale.gettext("Use %s"), item:full_name()))
    if can_store then menu:add(0, opts.holster_prompt == "" and locale.gettext("Holster item") or locale.gettext(opts.holster_prompt)) end
    for i, stored in ipairs(contents) do
      menu:add(i, fill(locale.gettext("Draw %s"), stored:display_name(1)))
    end
    index = menu:query()
  end
  if index < 0 then
    cancel(user)
  elseif index == 0 then
    if not user:fill_holster(item) then cancel(user) end
  else
    local worn = user:is_worn(item)
    user:draw_from_holster({ holder = item, index = index, penalties = not worn, cost = worn and opts.draw_cost or handling_cost })
  end
  return 0
end

---@type IuseFunctionTable
local holster = {
  read = function(given)
    local opts = read.with_integer_defaults(given, { holster_prompt = "", holster_msg = "", multi = 1, draw_cost = handling_cost })
    opts.skills = read.optional_table(given, "skills")
    opts.flags = read.optional_table(given, "flags")
    -- The native inventory filter reads these units including legacy numbers and relative overrides.
    opts.min_volume = given.min_volume or Volume.from_milliliter(0)
    opts.max_volume = given.max_volume or Volume.from_milliliter(0)
    opts.max_weight = given.max_weight or Mass.from_gram(0)
    opts.relative, opts.proportional = given.relative, given.proportional
    return opts
  end,
  use = use_holster,
  on_tick = use_holster,
  info = function(params)
    local opts = params.options
    local format = "<num> " .. gapi.volume_units_abbr()
    local lines = {
      { text = locale.vgettext("Can be activated to store a suitable item.", "Can be activated to store suitable items.", opts.multi) },
      { category = "TOOL", text = locale.gettext("Num items: "), format = "<num>", value = opts.multi },
      {
        category = "TOOL",
        text = locale.gettext("Item volume: Min: "),
        format = format,
        value = gapi.convert_volume(opts.min_volume),
        decimal = true,
        newline = false,
        lower_is_better = true,
      },
      { category = "TOOL", text = locale.gettext("  Max: "), format = format, value = gapi.convert_volume(opts.max_volume), decimal = true },
    }
    if opts.max_weight:to_milligram() > 0 then
      lines[#lines + 1] = {
        category = "TOOL",
        text = locale.gettext("Max item weight: "),
        format = fill(locale.gettext("<num> %s"), gapi.weight_units()),
        decimal = true,
        value = gapi.convert_weight(opts.max_weight),
      }
    end
    return lines
  end,
}

---@param params ItemUseParams
local function use_bandolier(params)
  local user, item = params.user, params.item
  local name = item:type_name(1)
  if wielded(params, name) then return 0 end
  local stack = item:get_contents()[1]
  local menu = UiList.new()
  menu:text(locale.gettext("Store ammo"))
  menu:add(0, fill(locale.gettext("Store ammo in %s"), name))
  menu:add(1, fill(locale.gettext("Unload %s"), name))
  local store, unload = assert(menu.entries[1]), assert(menu.entries[2])
  store.enable = not stack or stack.charges < params.options.capacity
  store:set_hotkey("r")
  unload.enable = stack ~= nil
  unload:set_hotkey("u")
  local choice = menu:query()
  if choice == 0 then
    user:fill_bandolier(item)
  elseif choice == 1 and not user:take_first_stack(item) then
    cancel(user)
  end
  return 0
end

---@type IuseFunctionTable
local bandolier = {
  read = function(given)
    local opts = read.with_integer_defaults(given, { capacity = 1, draw_cost = handling_cost })
    local ammo = type(given.ammo) == "string" and { given.ammo } or read.optional_table(given, "ammo")
    local seen, ids = {}, {}
    for _, id in ipairs(ammo) do
      if not seen[id] then ids[#ids + 1] = id end
      seen[id] = true
    end
    table.sort(ids)
    opts.ammo = ids
    return opts
  end,
  check = function(params)
    local errors = {}
    for _, id in ipairs(params.options.ammo) do
      if not AmmunitionTypeId.new(id):is_valid() then errors[#errors + 1] = "invalid ammotype " .. id .. "\n" end
    end
    if #errors > 0 then return table.concat(errors) end
  end,
  use = use_bandolier,
  on_tick = use_bandolier,
  info = function(params)
    local names, capacity = {}, params.options.capacity
    for _, id in ipairs(params.options.ammo) do
      names[#names + 1] = "<stat>" .. gapi.ammo_name(AmmunitionTypeId.new(id)) .. "</stat>"
    end
    if #names == 0 then return {} end
    local text = locale.vgettext("Can be activated to store a single round of ", "Can be activated to store up to <stat>%i</stat> rounds of ", capacity)
    return { { category = "TOOL", text = string.format(text, capacity), format = helpers.enumerate(names, "or") } }
  end,
}

return { holster = holster, bandolier = bandolier }
