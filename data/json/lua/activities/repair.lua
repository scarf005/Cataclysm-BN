-- Repairs with a tool such as a sewing kit or a welder, one attempt after another.
--
-- The first target is the tool, unless furniture or a vehicle stands in for it, and the second is
-- what to repair. The first of `values` says when to stop and ask again.

local common = require("lua/activities/common")
local add_choice = common.add_choice
local format = common.format

---@enum RepairRepeat
local Repeat = {
  ask = 0,
  once = 1,
  forever = 2,
  full = 3,
  event = 4,
}

---@param item Item
---@return string
local name_of = function(item) return item:tname(1, true, 0) end

---@class Repair
---@field user Character
---@field activity PlayerActivity
---@field main Item @the tool, which may hold the part that repairs
---@field tool Item
---@field how RepairTool

---@param params LuaActivityCallbackParams
---@return Repair?
local find_tool = function(params)
  local activity = params.activity
  local is_stand_in = #activity.values >= 2
  ---@type Item?
  local main
  if is_stand_in then
    main = activity:get_power_tool()
  else
    main = activity:get_target(1)
  end
  local use = activity.str_values[1] or "repair_item"
  local tool = main and main:find_usable(use)
  local how = tool and tool:get_repair_tool(use)
  if not main or not tool or not how then
    gdebug.log_error("repairing: the tool is gone")
    return nil
  end
  return { user = params.user, activity = activity, main = main, tool = tool, how = how }
end

---Tries once. Returns when to stop, or nil if the repair cannot go on at all.
---@param repair Repair
---@param target Item
---@return integer?
local try = function(repair, target)
  local user, activity, tool, how = repair.user, repair.activity, repair.tool, repair.how
  local choice = activity.values[1] or Repeat.ask
  local old_level = user:get_skill_level(how.skill)
  local charges = repair.main.charges
  local result = how:repair({ user = user, tool = tool, item = target })
  if result ~= "impossible" then
    if #activity.values < 2 and repair.main:is_on_map() then
      tool:ammo_consume(tool:ammo_required(), repair.main:bub_pos())
    else
      user:consume_charges(tool, tool:ammo_required())
    end
    activity:drain_power_source(tool, charges)
  end
  if not tool:units_sufficient(user) then
    user:add_msg({ player = string.format(locale.gettext("Your %s ran out of charges"), name_of(tool)) })
    return nil
  end

  -- Says why it stops, unless the item is gone, which is obvious.
  local destroyed = result == "destroyed"
  local stuck = destroyed
    or result == "impossible"
    or not how:can_repair({ user = user, item = target, say = true })
  if stuck then activity:drop_last_target() end

  local happened = result == "failure"
    or result == "success"
    or old_level ~= user:get_skill_level(how.skill)
  if
    choice == Repeat.once
    or (choice == Repeat.event and happened)
    or (choice == Repeat.full and (stuck or target:get_damage() <= 0))
  then
    return Repeat.ask
  end
  return choice
end

---@param repair Repair
---@param target Item
---@return string
local describe = function(repair, target)
  local user, tool, how = repair.user, repair.tool, repair.how
  local plan = how:plan({ user = user, item = target })
  if not plan.teaches then
    user:add_msg({ player = locale.gettext("You won't learn anything more by doing that.") })
  end

  local materials = {}
  for index, material in ipairs(plan.materials) do
    local color = material.nearby < plan.needed and "red" or "light_blue"
    materials[index] = format(
      locale.gettext("%s (<color_%s>%d</color>)"),
      material.item:obj():get_name(1),
      color,
      material.nearby
    )
  end

  return table.concat({
    format(locale.gettext("%s %s\n"), plan.action, name_of(target)),
    format(
      locale.gettext("Charges: <color_light_blue>%s/%s</color> %s (%s per use)\n"),
      tool:ammo_remaining(),
      tool:ammo_capacity(false),
      tool:ammo_current():obj():get_name(1),
      tool:ammo_required()
    ),
    string.format(locale.gettext("Materials available: %s\n"), table.concat(materials, ", ")),
    string.format(locale.gettext("Materials needed: <color_light_blue>%d</color>\n"), plan.needed),
    format(
      locale.gettext("Skill used: <color_light_blue>%s (%s)</color>\n"),
      how.skill:obj():name(),
      user:get_skill_level(how.skill)
    ),
    string.format(locale.gettext("Success chance: <color_light_blue>%.1f</color>%%\n"), 100 * plan.success),
    string.format(locale.gettext("Damage chance: <color_light_blue>%.1f</color>%%"), 100 * plan.damage),
  })
end

---Asks how often to repeat. Returns nil if the player cancels, and `Repeat.ask` to choose another item.
---@param title string
---@return integer?
local ask_repeat = function(title)
  local menu = UiList.new()
  menu:text(title)
  add_choice(menu, { text = locale.gettext("Repeat once"), hotkey = "1" })
  add_choice(menu, { text = locale.gettext("Repeat until reinforced"), hotkey = "2" })
  add_choice(menu, { text = locale.gettext("Repeat until fully repaired, but don't reinforce"), hotkey = "3" })
  add_choice(menu, { text = locale.gettext("Repeat until success/failure/level up"), hotkey = "4" })
  add_choice(menu, { text = locale.gettext("Back to item selection"), hotkey = "5" })
  local answers = { Repeat.once, Repeat.forever, Repeat.full, Repeat.event, Repeat.ask }
  return answers[menu:query() + 1]
end

---Gives the activity something to repair. Returns nil if the player chooses nothing.
---@param repair Repair
---@return Item?
local choose_target = function(repair)
  local user, how = repair.user, repair.how
  while true do
    local item = how:choose_item(user, repair.main)
    if not item then
      user:add_msg({ type = MsgType.info, player = locale.gettext("Never mind.") })
      return nil
    end
    if how:can_repair({ user = user, item = item, say = true }) then
      repair.activity:add_targets({ item })
      return item
    end
  end
end

---@param params LuaActivityCallbackParams
---@return boolean?
local finish = function(params)
  local user = params.user
  local activity = params.activity
  local repair = find_tool(params)
  if not repair then return end

  ---@type integer?
  local choice = activity.values[1] or Repeat.ask
  if activity:target_count() >= 2 and not activity:get_target(2) then activity:drop_last_target() end
  local target = activity:get_target(2)
  if target and choice ~= Repeat.ask then
    choice = try(repair, target)
    if not choice then return end
  end
  if not repair.how:can_use(user, repair.tool) then return end

  if activity:target_count() < 2 then
    target = choose_target(repair)
    choice = Repeat.ask
  end
  if not target then return end

  if choice == Repeat.ask then
    local title = describe(repair, target)
    repeat
      choice = ask_repeat(title)
      if not choice then return end
      local values = common.copy_values(activity)
      values[1] = choice
      activity.values = values
      if choice == Repeat.ask then
        activity:drop_last_target()
        return true
      end
      if choice == Repeat.full and target:get_damage() <= 0 then
        local text = locale.gettext("Your %s is already fully repaired.")
        user:add_msg({ type = MsgType.info, player = string.format(text, name_of(target)) })
        choice = Repeat.ask
      end
    until choice ~= Repeat.ask
  end

  activity.moves_left = repair.how.moves
  return true
end

---@param params LuaActivityCallbackParams
local turn = function(params)
  -- Speed counts, and so does how well the user sees fine details.
  params.activity:work_with_moves(params.user, 1 / params.user:fine_detail_vision_mod())
end

return { REPAIR_ITEM_TURN = turn, REPAIR_ITEM_FINISH = finish }
