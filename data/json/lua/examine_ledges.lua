-- Examine actions of ledges: jump, climb down, pull up a rope or spin a bridge. The jump also has its own command.

require("lua/lib/methods")
local common = require("lua/examine_common")
local jump_over_tile = require("lua/jump").jump_over_tile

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
---@return boolean
function Character:fall_from_ledge()
  local map = gapi.get_map()
  local pos = self:get_pos_ms()
  if self:can_fly() or map:ter_id_at(pos) ~= "t_open_air" then return false end
  local levels = 1
  while map:ter_id_at(pos + below) == "t_open_air" and map:can_fly_between(pos, pos + below) do
    pos = pos + below
    levels = levels + 1
  end
  gapi.change_level(-levels)
  return true
end

---Tells how the way down one level looks. Returns whether the user goes.
---@param climbing_cost integer?
---@return boolean
function Character:accepts_climb(climbing_cost)
  if self:has_item_with_id(ItypeId.new("grapnel"), false) then
    self:tell({ text = locale.gettext("You tie the rope around your waist and begin to climb down.") })
  elseif climbing_cost and climbing_cost < hard_climb then
    self:tell({ text = locale.gettext("You climb down.") })
  elseif climbing_cost then
    self:tell({ text = locale.gettext("You climb down but feel that it won't be easy to climb back up.") })
  elseif self:fall_damage_mod() > 0.8 then
    return gapi.query_yn(
      locale.gettext("You probably won't be able to get up and jumping down may hurt.  Jump?")
    )
  else
    return gapi.query_yn(locale.gettext("You probably won't be able to get back up.  Climb down?"))
  end
  return true
end

---@param pos TripointBubMs
function Character:climb_down(pos)
  local map = gapi.get_map()
  local levels = get_drop(pos)
  if levels == 0 then return self:tell({ text = locale.gettext("You can't climb down there.") }) end
  local climbing_cost = map:get_climbing_cost(pos + TripointRelMs.new(0, 0, -levels), pos)
  if levels > 1 then
    local text = locale.vgettext("Looks like %d story.  Jump down?", "Looks like %d stories.  Jump down?", levels)
    if not gapi.query_yn(string.format(text, levels)) then return end
  elseif not self:accepts_climb(climbing_cost) then
    return
  end

  local fall_damage = self:fall_damage_mod()
  self:mod_moves(-100 * (1 + math.floor(fall_damage)))
  self:set_pos_ms(pos)
  -- A hold or some luck makes the fall one level shorter.
  if (climbing_cost and climbing_cost > 0) or gapi.rng_float(0.8, 1.0) > fall_damage then gapi.change_level(-1) end
  map:trigger_trap_under(self)
end

---@param pos TripointBubMs
function Character:spin_bridge(pos)
  if not self:can_pay_for_mutation(trait_web_bridge) then return end
  local map = gapi.get_map()
  local start = self:get_pos_ms()
  local step = TripointRelMs.new(pos.x - start.x, pos.y - start.y, 0)
  local gap = {} ---@type TripointBubMs[]
  local tile = start + step
  for _ = 2, web_range do
    table.insert(gap, tile)
    tile = tile + step
    if map:ter_id_at(tile) ~= "t_open_air" then
      for _, open in ipairs(gap) do
        common.set_ter(open, "t_web_bridge")
      end
      return self:pay_for_mutation(trait_web_bridge)
    end
  end
  self:tell({ text = locale.gettext("There is nothing for your to attach your web to!") })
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
  if user:fall_from_ledge() then return end

  local menu = UiList.new()
  menu:text(locale.gettext("There is a ledge here.  What do you want to do?"))
  local actions = {} ---@type (fun())[]
  ---@param entry { text: string, hotkey: string, run: fun() }
  local offer = function(entry)
    menu:add_choice({ text = entry.text, hotkey = entry.hotkey })
    table.insert(actions, entry.run)
  end
  offer({ text = locale.gettext("Jump over."), hotkey = "j", run = function() jump_over_tile(params) end })
  offer({ text = locale.gettext("Climb down."), hotkey = "c", run = function() user:climb_down(pos) end })
  local rope = pos + below
  if map:has_furn_flag_at("REMOVE_FROM_ABOVE", rope) then
    local name = map:furn_name_at(rope)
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
    offer({ text = locale.gettext("Spin Web Bridge."), hotkey = "w", run = function() user:spin_bridge(pos) end })
  end

  local action = actions[menu:query() + 1]
  if not action then return user:tell({ text = locale.gettext("You decided to step back from the ledge.") }) end
  action()
end

return examine
