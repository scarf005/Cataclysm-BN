-- Examine actions of locked doors and safes, by the name that terrain and furniture
-- give in `examine_action`.

local common = require("lua/examine_common")
local furn_at, furn_name, ter_name = common.furn_at, common.furn_name, common.ter_name
local set_furn, tell, fill, one_in = common.set_furn, common.tell, common.fill, common.one_in

local ACT_CRACKING = ActivityTypeId.new("ACT_CRACKING")
local bionic_lockpick = BionicDataId.new("bio_lockpick")
local bionic_tools = BionicDataId.new("bio_tools")
local effect_earphones = EffectTypeId.new("earphones")
local flag_safecrack = JsonFlagId.new("SAFECRACK")
local item_toolset = ItypeId.new("toolset")
local skill_mechanics = SkillId.new("mechanics")

local examine = {}

---@class PryingTool
---@field name string
---@field level integer
---@field item Item? Nil for the tools of the bionic, which are no item.

---@param pos TripointBubMs
---@return boolean
local has_furn = function(pos) return furn_at(gapi.get_map(), pos) ~= "f_null" end

---Name of what is locked.
---@param pos TripointBubMs
---@return string
local target_name = function(pos)
  local map = gapi.get_map()
  if has_furn(pos) then return furn_name(map, pos) end
  local vehicle = map:get_vehicle_at(pos)
  return vehicle and vehicle:name() or ter_name(map, pos)
end

---Level of prying that opens what is on a tile.
---@param pos TripointBubMs
---@return integer
local needed_pry_level = function(pos)
  local map = gapi.get_map()
  if has_furn(pos) then return map:get_furn_at(pos):obj():pry_quality() end
  return map:get_ter_at(pos):obj():pry_quality()
end

---@param user Character
---@return boolean
local is_low = function(user)
  local mode = user:get_movement_mode()
  return mode == CharacterMoveMode.crouch or mode == CharacterMoveMode.prone
end

---The carried item with this action that is best at a quality.
---@param opts { user: Character, action: string, quality: string }
---@return Item?
local find_best_tool = function(opts)
  local best
  local can_use = function(item) return item:get_type():obj():can_use(opts.action) end
  for _, item in ipairs(opts.user:items_with(can_use)) do
    if not best or item:get_quality(opts.quality) > best:get_quality(opts.quality) then best = item end
  end
  return best
end

---@param user Character
---@return PryingTool?
local find_prying_tool = function(user)
  ---@type PryingTool?
  local tool
  local item = find_best_tool({ user = user, action = "CROWBAR", quality = "PRY" })
  if item then tool = { name = item:tname(1, true, 0), level = item:get_quality("PRY"), item = item } end
  if user:has_active_bionic(bionic_tools) then
    local toolset = gapi.create_item(item_toolset, -1)
    local level = toolset:get_quality("PRY")
    if not tool or level > tool.level then tool = { name = toolset:tname(1, true, 0), level = level } end
  end
  return tool
end

---@param params ExamineParams
---@param tool PryingTool
local pry = function(params, tool)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local name = has_furn(pos) and furn_name(map, pos) or ter_name(map, pos)
  --~ %1$s: terrain/furniture name, %2$s: prying tool name
  tell(user, fill(locale.gettext("You attempt to pry open the %1$s using your %2$s…"), name, tool.name))
  if tool.item then
    gapi.invoke_item(user, { item = tool.item, action = "CROWBAR", pos = pos })
  else
    gapi.invoke_item(user, { type = item_toolset, action = "CROWBAR", pos = pos })
  end
end

---Pries a safe open if a tool is strong enough and the user stands. Returns whether they tried.
---@param params ExamineParams
---@return boolean
local pry_safe = function(params)
  local needed = needed_pry_level(params.pos)
  if needed <= 0 or is_low(params.user) then return false end
  local tool = find_prying_tool(params.user)
  if not tool or tool.level < needed then return false end
  pry(params, tool)
  return true
end

---Starts to pick a lock. Returns whether the user had something to try it with.
---@param params ExamineParams
---@return boolean
local pick_lock = function(params)
  local user, pos = params.user, params.pos
  if user:has_bionic(bionic_lockpick) then
    local bionic = bionic_lockpick:obj()
    if user:get_power_level() < bionic.power_activate then
      local text = locale.gettext("You don't have enough power to activate your %s.")
      if user:is_avatar() then gapi.add_msg(MsgType.info, string.format(text, bionic:name())) end
      return false
    end
    user:mod_power_level(Energy.from_joule(-bionic.power_activate:to_joule()))
    if user:is_avatar() then
      gapi.add_msg(MsgType.info, string.format(locale.gettext("You activate your %s."), bionic:name()))
    end
    gapi.start_lockpick(user, {
      pos = pos,
      duration = TimeDuration.from_seconds(5),
      fake_tool = ItypeId.new(bionic:fake_item()),
    })
    return true
  end

  local tool = find_best_tool({ user = user, action = "PICK_LOCK", quality = "LOCKPICK" })
  if not tool then return false end
  local text = locale.gettext("You attempt to pick lock of %1$s using your %2$s…")
  tell(user, fill(text, target_name(pos), tool:tname(1, true, 0)))
  local use = { item = tool, action = "PICK_LOCK", pos = pos }
  local problem = gapi.get_item_use_problem(user, use)
  if not problem then
    gapi.invoke_item(user, use)
  elseif user:is_avatar() then
    gapi.add_msg(MsgType.bad, problem)
  end
  return true
end

---@param params ExamineParams
examine.locked_object_pickable = function(params)
  if pick_lock(params) then return end
  local text = locale.gettext("The %s is locked.  If only you had something to pick its lock…")
  gapi.add_msg(MsgType.info, string.format(text, target_name(params.pos)))
end

---@param params ExamineParams
examine.locked_object = function(params)
  local user, pos = params.user, params.pos
  local pickable = gapi.has_pickable_lock(pos)
  -- Who crouches would rather pick the lock.
  if pickable and is_low(user) and pick_lock(params) then return end

  -- A tool that is too weak for this leaves the lock to pick.
  local tool = find_prying_tool(user)
  if tool and tool.level >= needed_pry_level(pos) then return pry(params, tool) end
  if pickable and pick_lock(params) then return end

  local text
  if pickable then
    text = tool
        and locale.gettext(
          "The %s is locked.  If only you had something to pick its lock, or a stronger prying tool…"
        )
      or locale.gettext("The %s is locked.  If only you had something to pry it or pick its lock…")
  else
    text = tool and locale.gettext("The %s is locked, and your tools aren't strong enough to pry it open…")
      or locale.gettext("The %s is locked.  If only you had something to pry it…")
  end
  gapi.add_msg(MsgType.info, string.format(text, target_name(pos)))
end

---Two hours, less for a mechanic, for sharp senses and for a stethoscope, but at least five minutes.
---@param user Character
---@return TimeDuration
local safecracking_time = function(user)
  local minutes = 120 - 10 * user:get_skill_level(skill_mechanics)
  minutes = minutes - 5 * math.max(0, user:get_per() - 10)
  if user:has_item_with_flag(flag_safecrack, false) then minutes = minutes - 10 end
  -- Poor hearing takes longer.
  local hearing = 5 * (user:hearing_ability() - 1)
  return TimeDuration.from_seconds(math.floor(math.max(minutes - hearing, 5) * 60))
end

---Tries to find the combination by turning the dial and listening to the mechanism.
---@param params ExamineParams
examine.safe = function(params)
  local user, pos = params.user, params.pos
  if pry_safe(params) then return end

  -- Whoever is skilled enough needs no stethoscope.
  local can_decode = user:get_skill_level(skill_mechanics) >= 5
  if not can_decode then
    if user:hearing_ability() <= 1.5 and not user:has_item_with_flag(flag_safecrack, false) then
      user:mod_moves(-1000)
      -- The chance to guess three numbers up to 30.
      if one_in(27000) then
        tell(
          user,
          locale.gettext(
            "Lacking the skill to crack this without tools, you mess with the dial for a little bit… and it opens!"
          )
        )
        set_furn(pos, "f_safe_o")
      else
        tell(
          user,
          locale.gettext(
            "Lacking the skill to crack this without tools, you mess with the dial for a little bit."
          )
        )
      end
      return
    end
    if user:is_deaf() then
      gapi.add_msg(MsgType.info, locale.gettext("You can't crack a safe while deaf!"))
      return
    end
    if user:has_effect(effect_earphones) then
      gapi.add_msg(MsgType.info, locale.gettext("You can't crack a safe while listening to music!"))
      return
    end
  end

  local question = locale.gettext(
    "Attempt to crack the safe?\n\nUses a stethoscope, augmented hearing, or mechanics skill of 5 or higher."
  )
  if not gapi.query_yn(question) then return end
  gapi.add_msg(
    MsgType.info,
    can_decode and locale.gettext("You begin to expertly decode the safe.")
      or locale.gettext("You start cracking the safe.")
  )
  user:assign_lua_activity({ type = ACT_CRACKING, duration = safecracking_time(user), pos = pos })
end

---@param params ExamineParams
examine.gunsafe_el = function(params)
  if pry_safe(params) then return end
  if gapi.query_yn(locale.gettext("Attempt to hack this safe?")) then
    gapi.start_hacking(params.user, params.pos)
  end
end

return examine
