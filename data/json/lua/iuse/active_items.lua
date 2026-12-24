-- Uses that start a countdown or go on while an item is active, by the id that items name in `use_action`.

local helpers = require("lua/iuse/helpers")
local fill = helpers.fill
local one_in = helpers.one_in

local uses = {}

---@class CountdownOptions
---@field name string The text in menus, or empty for the usual one
---@field interval integer Turns, or 0 for `countdown_interval` of the item type
---@field message string

---@param item Item
---@param options CountdownOptions
---@return integer
local turns_of = function(item, options)
  return options.interval > 0 and options.interval or item:get_type():obj().countdown_interval
end

uses.countdown = {
  ---@return CountdownOptions
  read = function(options)
    return { name = options.name or "", interval = options.interval or 0, message = options.message or "" }
  end,
  get_name = function(params)
    ---@type CountdownOptions
    local options = params.options
    return options.name ~= "" and options.name or nil
  end,
  can_use = function(params)
    if params.item:is_active() then return false, locale.gettext("It's already been triggered.") end
    return true
  end,
  use = function(params)
    local user, item = params.user, params.item
    ---@type CountdownOptions
    local options = params.options
    if item:is_active() then return 0 end
    if options.message ~= "" and user:sees(params.pos) then
      user:tell({ text = fill(locale.gettext(options.message), item:full_name()) })
    end
    item:activate()
    item:set_counter(turns_of(item, options))
    return 0
  end,
  info = function(params)
    local item = params.item
    local lines = {
      { category = "TOOL", text = locale.gettext("Countdown: "), value = turns_of(item, params.options) },
    }
    for _, line in ipairs(item:get_use_info(item:get_type():obj():get_countdown_action())) do
      table.insert(lines, line)
    end
    return lines
  end,
}

---@class PassiveNoiseOptions
---@field held_message string What the user hears of an item they have
---@field noise_message string
---@field noise_variant string
---@field noise integer In dB, or 0 for no sound
---@field noise_chance integer The sound comes in one of so many turns

---@param params ItemUseParams
local make_noise = function(params)
  local user = params.user
  ---@type PassiveNoiseOptions
  local options = params.options
  if options.noise > 0 then
    gapi.sound({
      pos = params.pos,
      volume = ("%d dB"):format(options.noise),
      category = "activity",
      text = locale.gettext(options.noise_message),
      id = "tool",
      variant = options.noise_variant,
      source = user,
    })
  end
  if gapi.is_carrying(user, params.item) then user:tell({ text = locale.gettext(options.held_message) }) end
end

uses.passivenoise = {
  activatable = false,
  ---@return PassiveNoiseOptions
  read = function(options)
    return {
      held_message = options.held_message or "hsss",
      noise_message = options.noise_message or "hsss",
      noise_variant = options.noise_variant or "default",
      noise = options.noise or 0,
      noise_chance = options.noise_chance or 1,
    }
  end,
  use = function(params)
    make_noise(params)
    return 0
  end,
  on_tick = function(params)
    if one_in(params.options.noise_chance) then make_noise(params) end
  end,
}

return uses
