-- Examine actions of ledges: jump, climb down, pull up a rope or spin a bridge. The jump also has its own command.

local common = require("lua/examine_common")
local jump_over_tile = require("lua/jump").jump_over_tile
local ter_at, tell, add_choice = common.ter_at, common.tell, common.add_choice

local trait_web_bridge = MutationBranchId.new("WEB_BRIDGE")
local below = TripointRelMs.new(0, 0, -1)

-- A gap can be this wide for a bridge, less one.
local web_range = 6
-- Climbing back up that takes this many moves is hard.
local hard_climb = 200

local examine = { jump_over_tile = jump_over_tile }

---How many levels someone falls from a tile until something stops them.
---@param pos TripointBubMs
---@return integer
local get_drop = function(pos)
  local map = gapi.get_map()
  local levels = 0
  while map:can_fly_between(pos, pos + below) do
    pos = pos + below
    levels = levels + 1
  end
  return levels
end

---Lets the avatar fall if it stands on air. Returns whether it did.
---@param user Character
---@return boolean
local fall = function(user)
  local map = gapi.get_map()
  local pos = user:get_pos_ms()
  if user:can_fly() or ter_at(map, pos) ~= "t_open_air" then return false end
  local levels = 1
  while ter_at(map, pos + below) == "t_open_air" and map:can_fly_between(pos, pos + below) do
    pos = pos + below
    levels = levels + 1
  end
  gapi.change_level(-levels)
  return true
end

---Tells how the way down one level looks. Returns whether the user goes.
---@param user Character
---@param climbing_cost integer?
---@return boolean
local accepts_climb = function(user, climbing_cost)
  if user:has_item_with_id(ItypeId.new("grapnel"), false) then
    tell(user, locale.gettext("You tie the rope around your waist and begin to climb down."))
  elseif climbing_cost and climbing_cost < hard_climb then
    tell(user, locale.gettext("You climb down."))
  elseif climbing_cost then
    tell(user, locale.gettext("You climb down but feel that it won't be easy to climb back up."))
  elseif user:fall_damage_mod() > 0.8 then
    return gapi.query_yn(
      locale.gettext("You probably won't be able to get up and jumping down may hurt.  Jump?")
    )
  else
    return gapi.query_yn(locale.gettext("You probably won't be able to get back up.  Climb down?"))
  end
  return true
end

---@param user Character
---@param pos TripointBubMs
local climb_down = function(user, pos)
  local map = gapi.get_map()
  local levels = get_drop(pos)
  if levels == 0 then return tell(user, locale.gettext("You can't climb down there.")) end
  local climbing_cost = map:get_climbing_cost(pos + TripointRelMs.new(0, 0, -levels), pos)
  if levels > 1 then
    local text = locale.vgettext("Looks like %d story.  Jump down?", "Looks like %d stories.  Jump down?", levels)
    if not gapi.query_yn(string.format(text, levels)) then return end
  elseif not accepts_climb(user, climbing_cost) then
    return
  end

  local fall_damage = user:fall_damage_mod()
  user:mod_moves(-100 * (1 + math.floor(fall_damage)))
  user:set_pos_ms(pos)
  -- A hold or some luck makes the fall one level shorter.
  if (climbing_cost and climbing_cost > 0) or gapi.rng_float(0.8, 1.0) > fall_damage then gapi.change_level(-1) end
  map:trigger_trap_under(user)
end

---@param user Character
---@param pos TripointBubMs
local spin_bridge = function(user, pos)
  if not user:can_pay_for_mutation(trait_web_bridge) then return end
  local map = gapi.get_map()
  local start = user:get_pos_ms()
  local step = TripointRelMs.new(pos.x - start.x, pos.y - start.y, 0)
  local gap = {} ---@type TripointBubMs[]
  local tile = start + step
  for _ = 2, web_range do
    table.insert(gap, tile)
    tile = tile + step
    if ter_at(map, tile) ~= "t_open_air" then
      for _, open in ipairs(gap) do
        common.set_ter(open, "t_web_bridge")
      end
      return user:pay_for_mutation(trait_web_bridge)
    end
  end
  tell(user, locale.gettext("There is nothing for your to attach your web to!"))
end

---@param params ExamineParams
examine.ledge = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  if user.in_vehicle then
    if not user:can_fly() and not gapi.query_yn(locale.gettext("Do you really want to jump off the vehicle?")) then
      return
    end
    map:unboard_vehicle_at(user:get_pos_ms())
  end
  if fall(user) then return end

  local menu = UiList.new()
  menu:text(locale.gettext("There is a ledge here.  What do you want to do?"))
  local actions = {} ---@type (fun())[]
  ---@param entry { text: string, hotkey: string, run: fun() }
  local offer = function(entry)
    add_choice(menu, { text = entry.text, hotkey = entry.hotkey })
    table.insert(actions, entry.run)
  end
  offer({ text = locale.gettext("Jump over."), hotkey = "j", run = function() jump_over_tile(params) end })
  offer({ text = locale.gettext("Climb down."), hotkey = "c", run = function() climb_down(user, pos) end })
  local rope = pos + below
  if map:has_furn_flag_at("REMOVE_FROM_ABOVE", rope) then
    local name = common.furn_name(map, rope)
    offer({
      text = string.format(locale.gettext("Pull up the %s."), name),
      hotkey = "r",
      run = function()
        if user:is_avatar() then
          gapi.add_msg(MsgType.info, string.format(locale.gettext("You pull up the %s."), name))
        end
        map:take_down_furniture(rope, user:get_pos_ms())
      end,
    })
  end
  if user:has_trait(trait_web_bridge) then
    offer({ text = locale.gettext("Spin Web Bridge."), hotkey = "w", run = function() spin_bridge(user, pos) end })
  end

  local action = actions[menu:query() + 1]
  if not action then return tell(user, locale.gettext("You decided to step back from the ledge.")) end
  action()
end

return examine
