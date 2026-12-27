-- The activity continues long attempts and charges the tool when they finish.
local read = require("lua/iuse/read_options")
local fill = require("lua/iuse/helpers").fill

---@param params ItemUseParams
local function can_use(params)
  local user, item = params.user, params.item
  if user:is_underwater() then return false, locale.gettext("You can't do that while underwater.") end
  local needed = item:ammo_required()
  local ups = item:has_flag(JsonFlagId.new("USE_UPS")) and user:has_charges(ItypeId.new("UPS"), needed)
  if not ups and item:ammo_remaining() < needed then return false, locale.gettext("This tool doesn't have enough charges.") end
  if params.options.need_sunlight and Item.firestarter_sunlight(user:get_pos_ms()) <= 0 then
    return false, locale.gettext("You need direct sunlight to light a fire with this.")
  end
  return true
end

---@param user Character
---@param pos TripointBubMs
---@return TripointBubMs?
local function target(user, pos)
  if pos == user:get_pos_ms() then
    local chosen = gapi.choose_adjacent(locale.gettext("Light where?"))
    if not chosen then return end
    pos = chosen
  end
  if pos == user:get_pos_ms() then
    user:tell({ kind = MsgType.info, text = locale.gettext("You would set yourself on fire.") })
    user:tell({ text = locale.gettext("But you're already smokin' hot.") })
    return
  end
  local map = gapi.get_map()
  if map:get_field_int_at(pos, FieldTypeId.new("fd_fire"):int_id()) > 0 then
    user:tell({ kind = MsgType.info, text = locale.gettext("There is already a fire.") })
    return
  end
  for _, item in ipairs(map:get_items_at(pos):items()) do
    if item:type_id() == "brazier" then
      if not gapi.query_yn(locale.gettext("There's a brazier there but you haven't set it up to contain the fire.  Continue?")) then return end
      break
    end
  end
  return pos
end

---Keep the skill and sunlight rounding of the saved activity.
---@param n number
local function float(n) return (string.unpack("f", string.pack("f", n))) end

---@type IuseFunctionTable
local starter = {
  read = function(given)
    local opts = read.with_integer_defaults(given, { moves = 100, moves_slow = 1000, need_sunlight = false })
    if given.moves_slow == nil then opts.moves_slow = 10 * opts.moves end
    return opts
  end,
  can_use = can_use,
  use = function(params)
    local user, item, opts = params.user, params.item, params.options
    local light = opts.need_sunlight and Item.firestarter_sunlight(user:get_pos_ms()) or 1
    if light <= 0 then return 0 end
    local pos = target(user, params.pos)
    if not pos then return 0 end
    local map = gapi.get_map()
    local base = opts.moves_slow
    if map:has_fuel_at(pos, 100) then
      base = opts.moves
    elseif map:has_fuel_at(pos, 10) then
      base = (base + opts.moves) // 2
    end
    local modifier = float(0.8 ^ math.min(5, user:get_skill_level(SkillId.new("survival"))))
    local minimum = math.min(base, math.floor(math.sqrt(1 + base / 100) * 100))
    local moves = math.floor(float(math.max(minimum, math.floor(float(base * modifier))) / light))
    local minute = TimeDuration.from_minutes(1):to_turns() * 100
    if moves > minute then
      local text = opts.need_sunlight and locale.gettext("If the current weather holds, it will take around %d minutes to light a fire.")
        or locale.gettext("At your skill level, it will take around %d minutes to light a fire.")
      user:tell({ kind = MsgType.info, text = fill(text, moves // minute) })
    elseif moves < 200 and map:is_flammable(pos) then
      user:light_fire(pos)
      user:mod_moves(-moves)
      return item:charges_per_use()
    end
    local gain = math.floor(modifier + opts.moves / 100 + 2)
    user:assign_activity(ActivityTypeId.new("ACT_START_FIRE"), moves, gain, 0, item:full_name())
    user:get_activity():set_fire_target({ tool = item, pos = pos })
    return 0
  end,
}

return { firestarter = starter }
