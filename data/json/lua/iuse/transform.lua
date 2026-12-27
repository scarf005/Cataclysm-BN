-- Turning items on and off, opening containers and changing a whole suit of armor.
local read = require("lua/iuse/read_options")
local helpers = require("lua/iuse/helpers")
local fill = helpers.fill

---@alias TransformMessage string|{ str: string, ctxt: string? }

---@class TransformOptions
---@field target ItypeId
---@field container string
---@field target_charges integer
---@field rand_target_charges integer[]?
---@field target_ammo string
---@field set_timer boolean
---@field countdown integer
---@field active boolean
---@field moves integer
---@field need_dry boolean
---@field need_worn boolean
---@field need_wielding boolean
---@field need_fire integer
---@field need_charges integer
---@field transform_charges integer
---@field msg TransformMessage
---@field need_fire_msg TransformMessage
---@field need_charges_msg TransformMessage
---@field qualities_needed NamedAmount[]

---@class TransformSetOptions: TransformOptions
---@field flag string
---@field turn_off boolean
---@field set_charges integer
---@field set_charges_msg TransformMessage

---@param message TransformMessage
local function translated(message)
  if type(message) == "string" then return message == "" and "" or locale.gettext(message) end
  if message.ctxt then return locale.pgettext(message.ctxt, message.str) end
  return locale.gettext(message.str)
end

---@param value any
---@param default string
---@return TransformMessage
local function message(value, default)
  if value == nil then return default end
  if type(value) == "string" then return value end
  return { str = read.required_text(value, "str"), ctxt = value.ctxt }
end

---@param given table
local function options(given)
  local opts = read.with_integer_defaults(given, {
    moves = 0, active = false, countdown = 0, set_timer = false,
    target_charges = -1, target_ammo = "", container = "",
    need_dry = false, need_wielding = false, need_worn = false,
    need_fire = 0, need_charges = 0, transform_charges = 0,
  })
  opts.target = ItypeId.new(read.required_text(given, "target"))
  opts.msg = message(given.msg, "")
  opts.need_fire_msg = message(given.need_fire_msg, "You need a source of fire!")
  opts.need_charges_msg = message(given.need_charges_msg, "The %s is empty!")
  opts.need_fire = math.max(opts.need_fire, 0)
  opts.need_charges = math.max(opts.need_charges, 0)
  opts.qualities_needed = read.amounts(given, "qualities_needed")
  if opts.moves < 0 then error("transform actor specified negative moves", 0) end
  if opts.target_ammo ~= "" and opts.container ~= "" then
    error("Transform actor specified both ammo type and container type", 0)
  end
  if given.rand_target_charges ~= nil then
    if given.target_charges ~= nil then error("Transform actor specified both fixed and random target charges", 0) end
    local amounts = read.optional_table(given, "rand_target_charges")
    if #amounts < 2 then error("You must specify two or more values to choose between", 0) end
    for _, amount in ipairs(amounts) do
      if math.type(amount) ~= "integer" then error("Expected whole target charges", 0) end
    end
    opts.rand_target_charges = amounts
  end
  return opts
end

---@param params ItemCheckParams
local function check(params)
  ---@type TransformOptions
  local opts = params.options
  if not opts.target:is_valid() then return "Invalid transform target: " .. opts.target:str() end
  if opts.container ~= "" then
    if not ItypeId.new(opts.container):is_valid() then return "Invalid transform container: " .. opts.container end
    if opts.target_charges > 1 and not opts.target:obj():is_stackable() then
      return "Transform target with container must be an item with charges, got non-charged: " .. opts.target:str()
    end
  end
end

---@param params ItemInfoParams
---@return ItemInfoLine[]
local function info(params)
  ---@type TransformOptions
  local opts = params.options
  local target = gapi.create_item(opts.target, math.max(1, opts.target_charges))
  local fit = JsonFlagId.new("FIT")
  if params.item:has_flag(fit) then target:set_flag(fit) end
  ---@type ItemInfoLine[]
  local lines = { { category = "TOOL", text = fill(locale.gettext("<bold>Turns into</bold>: %s"), target:full_name()) } }
  if opts.countdown > 0 then
    table.insert(lines, { category = "TOOL", text = locale.gettext("Countdown: "), value = opts.countdown })
  end
  if opts.target:obj():can_use("explosion") then
    for _, line in ipairs(target:get_use_info("explosion")) do table.insert(lines, line) end
  end
  return lines
end

---@param params ItemUseParams
local function can_use(params)
  ---@type TransformOptions
  local opts = params.options
  if opts.need_dry and params.user:is_underwater() then
    return false, locale.gettext("This item cannot be used while underwater.")
  end
  if #opts.qualities_needed > 0 then
    local missing = params.user:missing_adjacent_qualities(opts.qualities_needed)
    if #missing > 0 then
      local text = locale.vgettext("You need a tool with %s.", "You need tools with %s.", #missing)
      return false, fill(text, helpers.enumerate(missing, "and"))
    end
  end
  return true
end

---@param params ItemUseParams
local function possessed(params)
  return gapi.is_carrying(params.user, params.item)
    or (params.item:has_flag(JsonFlagId.new("ALLOWS_REMOTE_USE")) and params.user:get_pos_ms():square_dist(params.pos) == 1)
end

---@param params ItemUseParams
---@param held boolean
local function ready(params, held)
  local user, item = params.user, params.item
  ---@type TransformOptions
  local opts = params.options
  if item:has_flag(JsonFlagId.new("DIGITAL_READER")) and opts.target:obj():can_use("MP3_ON") and not digital_media.select_music(user, item) then
    return false
  end
  ---@param text string
  local function refuse(text)
    user:tell({ kind = MsgType.info, text = fill(text, item:full_name()) })
    return false
  end
  if held and opts.need_worn and not user:is_worn(item) then
    return refuse(locale.gettext("You need to wear the %1$s before activating it."))
  end
  if held and opts.need_wielding and not user:is_wielding(item) then
    return refuse(locale.gettext("You need to wield the %1$s before activating it."))
  end
  local needed = math.max(opts.need_charges, opts.transform_charges)
  if needed > 0 then
    if item:has_flag(JsonFlagId.new("POWERARMOR_MOD")) and user:can_interface_armor() then
      if not held then return false end
      if user:get_power_level():to_kilojoule() < needed then return refuse(translated(opts.need_charges_msg)) end
    elseif not item:units_sufficient(user, needed) then
      return refuse(translated(opts.need_charges_msg))
    end
  end
  if held and opts.need_fire > 0 then
    if not user:use_charges_if_avail(ItypeId.new("fire"), opts.need_fire) then return refuse(translated(opts.need_fire_msg)) end
    if user:is_underwater() then return refuse(locale.gettext("You can't do that while underwater")) end
  end
  return true
end

---@param params ItemUseParams
---@param timer integer
local function convert(params, timer)
  local item = params.item
  ---@type TransformOptions
  local opts = params.options
  if opts.container ~= "" then
    item:convert(ItypeId.new(opts.container))
    item:put_in(gapi.create_item(opts.target, math.max(opts.target_charges, 1)))
    return
  end
  item:convert(opts.target)
  local qty = opts.target_charges
  local amounts = opts.rand_target_charges
  if amounts then
    local index = gapi.rng(1, #amounts - 1)
    qty = gapi.rng(assert(amounts[index]), assert(amounts[index + 1]))
  elseif qty < 0 then
    if opts.set_timer then item:set_charges(timer) end
    return
  end
  local ammo = opts.target_ammo ~= "" and ItypeId.new(opts.target_ammo) or item:ammo_current()
  if ammo:is_null() then item:set_charges(qty) else item:ammo_set(ammo, qty) end
  if item:is_gun() then
    local gun = opts.target:obj():slot_gun()
    for _, id in ipairs(gun.built_in_mods) do
      local mod = gapi.create_item(id, qty)
      mod:set_flag(JsonFlagId.new("IRREMOVABLE"))
      item:put_in(mod)
    end
    for _, id in ipairs(gun.default_mods) do item:put_in(gapi.create_item(id, qty)) end
  end
end

---@param params ItemUseParams
local function transform(params)
  local user, item = params.user, params.item
  ---@type TransformOptions
  local opts = params.options
  local held = possessed(params)
  if not ready(params, held) then return 0 end
  local timer = opts.target:obj():maximum_charges()
  if opts.set_timer and not user:is_npc() then
    local popup = PopupInputStr.new()
    popup:title(locale.gettext("Set the timer to (0 to cancel)?"))
    timer = popup:query_int()
    if timer <= 0 then
      user:tell({ text = locale.gettext("Never mind.") })
      return 0
    end
    user:tell({ text = fill(locale.gettext("You set the timer on the %s's to %d."), item:full_name(), timer) })
  end
  if opts.transform_charges ~= 0 then user:consume_charges(item, opts.transform_charges) end
  local text = translated(opts.msg)
  if held and text ~= "" then user:tell({ text = fill(text, item:full_name()) }) end
  if user:is_npc() and gapi.get_avatar():sees(user) then
    local action = item:has_flag(JsonFlagId.new("COMBAT_NPC_ON")) and locale.gettext("%s deactivates their %s.")
      or locale.gettext("%s activates their %s.")
    gapi.add_msg(MsgType.info, fill(action, user:disp_name(false, false), item:display_name(1)))
  end
  if held then user:mod_moves(-opts.moves) end
  user:begin_transform(item)
  convert(params, timer)
  user:finish_transform({
    item = item, active = opts.active or opts.countdown ~= 0,
    countdown = opts.countdown > 0 and opts.countdown or item:get_type():obj().countdown_interval,
  })
  return 0
end

---@param params ItemUseParams
local function too_soon(params)
  if params.item:age():to_turns() >= params.options.transform_age then return false end
  params.user:tell({ kind = MsgType.info, text = locale.gettext(params.options.not_ready_msg) })
  return true
end

---@param params ItemUseParams
local function change_set(params)
  local user, item = params.user, params.item
  ---@type TransformSetOptions
  local opts = params.options
  if opts.set_charges > 0 then
    local powered = item:is_power_armor() and user:can_interface_armor()
    if (powered and not user:has_power()) or (not powered and not item:units_sufficient(user, opts.set_charges)) then
      if possessed(params) then user:tell({ kind = MsgType.info, text = fill(translated(opts.set_charges_msg), item:full_name()) }) end
      return 0
    end
  end
  transform(params)
  local flag = JsonFlagId.new(opts.flag)
  for _, piece in ipairs(user:get_worn_items()) do
    if piece:has_flag(flag) and piece:is_active() == opts.turn_off then
      local linked = piece:get_type():obj():get_use_options("set_transformed")
      if linked then
        transform({ user = user, item = piece, pos = params.pos, options = linked })
      else
        gdebug.debugmsg("Expected set_transformed function")
      end
    end
  end
  return 0
end

---@type table<string, IuseFunctionTable>
local uses = {
  transform = { read = options, check = check, info = info, can_use = can_use, use = transform },
  delayed_transform = {
    read = function(given)
      local opts = options(given)
      opts.not_ready_msg = read.required_text(given, "not_ready_msg")
      if math.type(given.transform_age) ~= "integer" then error("Expected an integer transform_age", 0) end
      opts.transform_age = given.transform_age
      return opts
    end,
    check = check, info = info, can_use = can_use,
    on_tick = function(params) too_soon(params) end,
    use = function(params) return too_soon(params) and 0 or transform(params) end,
  },
  set_transform = {
    read = function(given)
      local opts = options(given)
      local suit = read.with_integer_defaults(given, { flag = "", turn_off = false, set_charges = 0 })
      opts.flag, opts.turn_off = suit.flag, suit.turn_off
      opts.set_charges = math.max(0, suit.set_charges)
      opts.set_charges_msg = message(given.set_charges_msg, "The %s is empty!")
      return opts
    end,
    check = check, info = info, can_use = can_use, use = change_set,
  },
  set_transformed = {
    read = function(given)
      local opts = options(given)
      local part = read.with_integer_defaults(given, { dependencies = "", restricted = true })
      opts.dependencies, opts.restricted = part.dependencies, part.restricted
      return opts
    end,
    check = check, info = info, use = transform,
    can_use = function(params)
      if params.options.restricted then return false, locale.gettext("Activate via main piece.") end
      return true
    end,
  },
}

return uses
