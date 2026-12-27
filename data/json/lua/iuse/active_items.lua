-- Uses that start a countdown or go on while an item is active, by the id that items name in `use_action`.

local helpers = require("lua/iuse/helpers")
local fill = helpers.fill
local one_in = helpers.one_in

local uses = {}

local skill_survival = SkillId.new("survival")
local fish_group = MonsterGroupId.new("GROUP_FISH")
local no_age = TimeDuration.from_turns(0)
local fishing_time = TimeDuration.from_hours(3)

---The same score warns before placement and determines the catch when the trap finishes.
---@param params ItemUseParams
---@param spot integer
local trap_score = function(params, spot)
  return -250 + 15 * spot + params.item.charges * (params.user:get_skill_level(skill_survival) + 2 * spot)
end

---@param score integer
local fish_caught = function(score)
  if score >= 200 then return gapi.rng(2, 4) end
  if score >= 100 then return gapi.rng(1, 2) end
  if score >= 50 then return gapi.rng(0, 2) end
  if score >= 0 then return gapi.rng(0, 1) end
  return 0
end

uses.FISH_TRAP = {
  ---@param params ItemUseParams
  use = function(params)
    local user, item = params.user, params.item
    if item:is_active() then
      item:deactivate()
      return 0
    end
    if item.charges < 0 then
      item.charges = 0
      return 0
    end
    if user:is_kept_by_riding() or user:is_kept_by_diving() then return 0 end
    if item.charges == 0 then
      user:tell({ text = locale.gettext("Fish are not foolish enough to go in here without bait.") })
      return 0
    end

    local pos = gapi.choose_adjacent(locale.gettext("Put fish trap where?"))
    if not pos then return 0 end
    local map = gapi.get_map()
    if not map:has_flag_at("FISHABLE", pos) then
      user:tell({ kind = MsgType.info, text = locale.gettext("You can't fish there!") })
      return 0
    end
    local spot = gapi.good_fishing_spot(pos)
    if spot == 0 then return 0 end
    if trap_score(params, spot) < 0
      and not gapi.query_yn(
        locale.gettext("With your survival skill and this much bait, you will never catch a fish here.  Set it anyway?")
      )
    then
      return 0
    end

    item:activate()
    item:set_age(no_age)
    map:add_item(pos, item:detach())
    user:tell({
      kind = MsgType.info,
      text = locale.gettext("You place the fish trap, in three hours or so you may catch some fish."),
    })
    return 0
  end,
  ---@param params ItemUseParams
  on_tick = function(params)
    local item = params.item
    if item.charges == 0 then
      item:deactivate()
      return
    end
    local age = item:age()
    if age:to_turns() <= fishing_time:to_turns() then return end
    item:deactivate()

    local map, pos = gapi.get_map(), params.pos
    if not map:has_flag_at("FISHABLE", pos) then return end
    local score = trap_score(params, gapi.good_fishing_spot(pos))
    item.charges = 0
    local caught = fish_caught(score)
    if caught == 0 then
      params.user:practice(skill_survival, gapi.rng(10, 25), 99, false)
      return
    end

    -- A late tick still dates each fish to the first three hours after placement.
    local placed = gapi.current_turn() - age
    local group = monster_groups.get_monsters_from_group(fish_group)
    for _ = 1, caught do
      params.user:practice(skill_survival, gapi.rng(4, 8), 99, false)
      local fish = assert(group[gapi.rng(1, #group)], "GROUP_FISH is empty")
      map:create_corpse_at(pos, fish, placed + no_age:make_random(fishing_time))
    end
  end,
}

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
  ---@param options table
  ---@return CountdownOptions
  read = function(options)
    return { name = options.name or "", interval = options.interval or 0, message = options.message or "" }
  end,
  ---@param params { options: CountdownOptions }
  get_name = function(params)
    ---@type CountdownOptions
    local options = params.options
    return options.name ~= "" and options.name or nil
  end,
  ---@param params ItemUseParams
  can_use = function(params)
    if params.item:is_active() then return false, locale.gettext("It's already been triggered.") end
    return true
  end,
  ---@param params ItemUseParams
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
  ---@param params ItemInfoParams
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
  ---@param options table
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
  ---@param params ItemUseParams
  use = function(params)
    make_noise(params)
    return 0
  end,
  ---@param params ItemUseParams
  on_tick = function(params)
    if one_in(params.options.noise_chance) then make_noise(params) end
  end,
}

return uses
