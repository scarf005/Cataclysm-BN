-- A repair action can have any item_action_type. The activity keeps that name, so it
-- can find the same use again after a save, even on tools with several uses.
local helpers = require("lua/iuse/helpers")
local read = require("lua/iuse/read_options")
local fill = helpers.fill
local damage_level = 1000
local fit = JsonFlagId.new("FIT")
local varsize = JsonFlagId.new("VARSIZE")
local small = JsonFlagId.new("UNDERSIZE")
local large = JsonFlagId.new("OVERSIZE")
local no_repair = JsonFlagId.new("NO_REPAIR")
local primitive = JsonFlagId.new("PRIMITIVE_RANGED_WEAPON")

---@class RepairTool
---@field item_action_type string
---@field materials string[]
---@field skill SkillId
---@field move_cost integer
---@field moves integer
---@field cost_scaling number
---@field tool_quality integer
---@field trains_skill_to integer
local Tool = {}
Tool.__index = Tool

---@param given table
---@return RepairTool
local function load(given)
  local opts = read.with_defaults(given, { tool_quality = 0, move_cost = 500, trains_skill_to = 5 })
  opts.moves = opts.move_cost
  opts.item_action_type = read.required_text(given, "item_action_type")
  opts.skill = SkillId.new(read.required_text(given, "skill"))
  if not opts.skill:is_valid() then error("Invalid skill", 0) end
  if type(given.cost_scaling) ~= "number" then error("cost_scaling must be a number", 0) end
  opts.cost_scaling = given.cost_scaling
  if type(given.materials) ~= "table" then error("materials must be an array", 0) end
  local seen = {}
  opts.materials = {}
  for _, id in ipairs(given.materials) do
    if type(id) ~= "string" then error("materials must contain names", 0) end
    if not seen[id] then table.insert(opts.materials, id) end
    seen[id] = true
  end
  table.sort(opts.materials)
  return setmetatable(opts, Tool)
end

---@param use string
---@return RepairTool?
function Item:get_repair_tool(use)
  local tool = self:find_usable(use)
  local opts = tool and tool:get_type():obj():get_use_options(use)
  if opts and opts.item_action_type == use then return opts --[[@as RepairTool]] end
end

---@param user Character
---@param tool Item
function Tool:can_use(user, tool)
  if user:is_kept_by_diving() then return false end
  if user:is_mounted() then
    user:add_msg({
      type = MsgType.bad,
      player = locale.gettext("You can't do that while mounted."),
      npc = locale.gettext("<npcname> can't do that while mounted."),
    })
    return false
  end
  if not user:can_see_fine_details() then
    user:tell({ kind = MsgType.info, text = locale.gettext("You can't see to do that!") })
    return false
  end
  if not tool:units_sufficient(user) then
    user:tell({ kind = MsgType.info, text = locale.gettext("Your tool does not have enough charges to do that.") })
    return false
  end
  return true
end

---@param target Item
---@return MaterialTypeId[]
function Tool:matching(target)
  local found = {}
  for _, name in ipairs(self.materials) do
    local mat = MaterialTypeId.new(name)
    if target:is_made_of(mat) then table.insert(found, mat) end
  end
  return found
end

---@class RepairTarget
---@field user Character
---@field item Item
---@field say? boolean

---@param job RepairTarget
---@param check boolean
function Tool:components(job, check)
  local user, target = job.user, job.item
  local matches = self:matching(target)
  if #matches == 0 then
    if job.say then
      user:tell({ kind = MsgType.info, text = fill(locale.gettext("Your %s is not made of any of:"), target:full_name()) })
      for _, name in ipairs(self.materials) do
        local mat = MaterialTypeId.new(name):obj()
        user:tell({ kind = MsgType.info, text = fill(locale.gettext("%s (repaired using %s)"), mat:name(), mat:repaired_with():obj():get_name(2)) })
      end
    end
    return false
  end
  local nearby = user:crafting_inventory()
  local needed = target:repair_amount({ scaling = self.cost_scaling, check = check })
  local parts, seen = {}, {}
  for _, mat in ipairs(matches) do
    local part = mat:obj():repaired_with()
    if not seen[part:str()] and nearby:can_supply({ type = part, count = needed }) then
      seen[part:str()] = true
      table.insert(parts, part)
    end
  end
  if #parts == 0 then
    if job.say then
      for _, mat in ipairs(matches) do
        local part = mat:obj():repaired_with()
        local have = nearby:component_count({ type = part, shortage = needed })
        local text = locale.gettext("You don't have enough %s to do that.  Have: %d, need: %d")
        user:tell({ kind = MsgType.info, text = fill(text, part:obj():get_name(2), have, needed) })
      end
    end
    return false
  end
  if not check then user:consume_alternative({ types = parts, count = needed }) end
  return true
end

---@param job RepairTarget
function Tool:can_repair(job)
  local target, user = job.item, job.user
  ---@param text string
  local function refuse(text)
    if job.say then user:tell({ kind = MsgType.info, text = text }) end
    return false
  end
  if target:is_null() then return refuse(locale.gettext("You do not have that item!")) end
  if target:is_firearm() then return refuse(locale.gettext("That requires gunsmithing tools.")) end
  if (target:is_stackable() and not target:takes_stack_damage()) or target:has_flag(no_repair) then
    return refuse(locale.gettext("You cannot repair this type of item."))
  end
  for _, name in ipairs(self.materials) do
    if MaterialTypeId.new(name):obj():repaired_with() == target:get_type() then
      return refuse(locale.gettext("This can be used to repair other items, not itself."))
    end
  end
  if not self:components(job, true) then return false end
  local resize = (user:get_size() == MonsterSize.TINY) ~= target:has_flag(small)
  if target:has_flag(varsize) and (not target:has_flag(fit) or (resize and target:sizing_matters(user))) then return true end
  if target:get_damage() > 0 then return true end
  if target:get_damage() <= target:get_min_damage() then
    return refuse(fill(locale.gettext("Your %s is already enhanced to its maximum potential."), target:full_name()))
  end
  if target:has_flag(primitive) or not target:reinforceable() then
    return refuse(fill(locale.gettext("You cannot improve your %s any more this way."), target:full_name()))
  end
  return true
end

---@param job RepairTarget
---@return string
function Tool:action(job)
  local target = job.item
  if target:get_damage() > 0 then return "repair" end
  if target:has_flag(varsize) then
    if not target:has_flag(fit) then return "refit" end
    local you = gapi.get_avatar()
    if not target:has_flag(large) and target:sizing_matters(you) then
      local tiny = you:get_size() == MonsterSize.TINY
      if tiny and not target:has_flag(small) then return "down" end
      if not tiny and target:has_flag(small) then return "up" end
    end
  end
  if target:get_damage() > target:get_min_damage() then return "reinforce" end
  return job.user:get_skill_level(self.skill) < self.trains_skill_to and "practice" or "nothing"
end

-- Round intermediate results as in the original single-precision rolls.
---@param n number
local function float(n) return (string.unpack("f", string.pack("f", n))) end

---@param job RepairTarget
function Tool:chances(job)
  local target, user = job.item, job.user
  local action = self:action(job)
  local levels = user:repair_difficulty(target)
  local difficulty = assert(levels[1])
  if action == "repair" then
    difficulty = difficulty + target:get_damage_level(4)
  elseif action == "refit" or action == "reinforce" then
    difficulty = difficulty + target:get_max_damage() // damage_level + (action == "reinforce" and 2 or 0)
  elseif action == "practice" then
    difficulty = difficulty * 2
  end
  local skill = float(user:get_skill_level(self.skill) * float(1 + float(self.tool_quality / 10)))
  local damage = float(float(float(difficulty - skill) - float(user:get_dex() / 5)) / 100)
  damage = math.max(0, math.min(1, damage))
  local success = float(float(float(10 + 2 * skill) - 2 * difficulty) / 100)
  return { action = action, success = math.max(0, math.min(float(1 - damage), success)), damage = damage, practice = assert(levels[2]) }
end

---@param job RepairTarget
---@return RepairPlan
function Tool:plan(job)
  local chance = self:chances(job)
  local names = {
    nothing = locale.gettext("Nothing"), repair = locale.gettext("Repairing"), refit = locale.gettext("Refitting"),
    down = locale.gettext("Downsizing"), up = locale.gettext("Upsizing"), reinforce = locale.gettext("Reinforcing"),
    practice = locale.gettext("Practicing"),
  }
  ---@type RepairPlan
  local result = {
    action = names[chance.success <= 0 and "practice" or chance.action],
    teaches = chance.action ~= "nothing", success = chance.success, damage = chance.damage,
    needed = job.item:repair_amount({ scaling = self.cost_scaling, check = true }),
    materials = {},
  }
  local nearby, seen = job.user:crafting_inventory(), {}
  for _, mat in ipairs(self:matching(job.item)) do
    local part = mat:obj():repaired_with()
    if not seen[part:str()] then
      local count = nearby:can_supply({ type = part, count = 1 }) and nearby:component_count({ type = part }) or 0
      table.insert(result.materials, { item = part, nearby = count })
      seen[part:str()] = true
    end
  end
  ---@param a { item: ItypeId, nearby: integer }
  ---@param b { item: ItypeId, nearby: integer }
  local function by_id(a, b) return a.item:str() < b.item:str() end
  table.sort(result.materials, by_id)
  return result
end

---@param text string
---@param color string?
local function colored(text, color)
  return "<color_c_" .. (color or "white") .. ">" .. text .. "</color>"
end

---@param user Character
---@param tool Item
function Tool:choose_item(user, tool)
  local counts = {}
  return user:choose_repair({
    hint = fill(locale.gettext("Tool: <color_cyan>%s</color>"), tool:display_name(1)) .. " | "
      .. fill(locale.gettext("Skill used: <color_cyan>%s (%d)</color>"), self.skill:obj():name(), user:get_skill_level(self.skill)),
    none = fill(locale.gettext("You have no items that could be repaired with a %s."), tool:type_name(1)),
    ---@param it Item
    show = function(it)
      return it ~= tool and not it:is_stackable() and not it:is_firearm() and not it:has_flag(no_repair)
        and (it:get_damage() >= 0 or (it:has_flag(varsize) and not it:has_flag(fit))) and #self:matching(it) > 0
    end,
    ---@param it Item
    columns = function(it)
      local needed = it:repair_amount({ scaling = self.cost_scaling, check = true })
      local nearby, list, seen = user:crafting_inventory(), {}, {}
      for _, mat in ipairs(self:matching(it)) do
        local part = mat:obj():repaired_with()
        local id = part:str()
        if not counts[id] then
          counts[id] = nearby:can_supply({ type = part, count = 1 }) and nearby:component_count({ type = part }) or 0
        end
        if counts[id] > 0 and not seen[id] then
          local text = fill(locale.gettext("%s (%d)"), part:obj():get_name(1), counts[id])
          table.insert(list, colored(text, counts[id] < needed and "red" or nil))
          seen[id] = true
        end
      end
      local chance = self:chances({ user = user, item = it })
      local good, bad = chance.success, chance.damage
      local safe = bad == 0 and good > 0 and "light_green" or nil
      return {
        #list > 0 and table.concat(list, ", ") or locale.gettext("<color_red>NONE</color>"),
        fill(locale.gettext("%d"), needed),
        colored(("%.1f%%"):format(float(100 * good)), good == 0 and "yellow" or safe),
        colored(("%.1f%%"):format(float(100 * bad)), bad > good and "yellow" or safe),
      }
    end,
  })
end

---@param job RepairTarget
---@param action string
function Tool:improve(job, action)
  local target, user = job.item, job.user
  if action == "repair" then
    local before, damage = target:durability_indicator(true), target:get_damage()
    self:components(job, false)
    target:set_damage(math.max(0, damage - damage_level))
    local text = damage > damage_level and locale.gettext("You repair your %s!  ( %s-> %s)")
      or locale.gettext("You repair your %s completely!  ( %s-> %s)")
    user:tell({ kind = MsgType.good, text = fill(text, target:tname(1, false, 0), before, target:durability_indicator(true)) })
  else
    local name = target:full_name()
    if action == "refit" then
      user:tell({ kind = MsgType.good, text = fill(locale.gettext("You take your %s in, improving the fit."), name) })
      target:set_flag(fit)
    elseif action == "down" then
      user:tell({ kind = MsgType.good, text = fill(locale.gettext("You resize the %s to accommodate your tiny build."), name) })
      target:set_flag(small)
    elseif action == "up" then
      user:tell({ kind = MsgType.good, text = fill(locale.gettext("You adjust the %s back to its normal size."), name) })
      target:unset_flag(small)
    else
      user:tell({ kind = MsgType.good, text = fill(locale.gettext("You make your %s extra sturdy."), name) })
      target:mod_damage(-damage_level)
    end
    self:components(job, false)
  end
  user:on_repair(target)
end

---@param opts { user: Character, tool: Item, item: Item }
function Tool:repair(opts)
  local user, target = opts.user, opts.item
  if not self:can_use(user, opts.tool) then return "cannot_use_tool" end
  if not self:can_repair({ user = user, item = target, say = true }) then return "impossible" end
  local chance = self:chances(opts)
  local roll = float(gapi.rng_float(0, 1))
  if chance.action == "nothing" then
    user:tell({ kind = MsgType.bad, text = locale.gettext("You won't learn anything more by doing that.") })
    return "impossible"
  end
  local cap = self.trains_skill_to - 1
  user:practice(self.skill, user:get_skill_level(self.skill) > cap and 0 or math.max(1, chance.practice), cap, false)
  if roll > float(1 - chance.damage) then
    local before = target:durability_indicator(true)
    local destroyed = target:mod_damage(damage_level)
    local text = locale.gettext("You damage your %s!  ( %s-> %s)")
    user:tell({ kind = MsgType.bad, text = fill(text, target:tname(1, false, 0), before, target:durability_indicator(true)) })
    if destroyed then
      user:discard_broken(target)
      return "destroyed"
    end
    return "failure"
  end
  if chance.action == "practice" then return "retry" end
  if chance.action == "reinforce" and (target:has_flag(primitive) or not target:reinforceable()) then
    user:tell({ kind = MsgType.info, text = fill(locale.gettext("You cannot improve your %s any more this way."), target:full_name()) })
    return "impossible"
  end
  if roll >= chance.success then return "retry" end
  self:improve(opts, chance.action)
  return "success"
end

---@param params ItemUseParams
local function start(params)
  local user, tool = params.user, params.item
  local opts = params.options --[[@as RepairTool]]
  if opts:can_use(user, tool) then
    user:assign_activity(ActivityTypeId.new("ACT_REPAIR_ITEM"), 0, user:get_item_position(tool), -2147483648, "")
    local activity = user:get_activity()
    activity:add_str_value(opts.item_action_type)
    activity:add_targets({ tool })
  end
  return 0
end

---@type IuseFunctionTable
local repair = {
  read = load, use = start, on_tick = start,
  ---@param params { options: RepairTool }
  get_name = function(params)
    local names = {}
    for _, name in ipairs(params.options.materials) do
      table.insert(names, locale.gettext(MaterialTypeId.new(name):obj():name()))
    end
    return fill(locale.gettext("Repair/Refit %s"), helpers.enumerate(names, "and"))
  end,
}

return { repair_item = repair }
