-- The jump over an adjacent tile: from the jump command and from the menu of a ledge.

require("lua/lib/methods")
local common = require("lua/examine_common")
local one_in = common.one_in

local trait_fish = MutationBranchId.new("THRESH_FISH")
local trait_parkour = MutationBranchId.new("PARKOUR")
local trait_bad_knees = MutationBranchId.new("BADKNEES")
local trait_thick_skin = MutationBranchId.new("THICKSKIN")
local effect_bleed = EffectTypeId.new("bleed")
local effect_downed = EffectTypeId.new("downed")
local binding_effects = { EffectTypeId.new("grabbed"), EffectTypeId.new("zapped"), EffectTypeId.new("stunned") }
local trap_ledge = TrapId.new("tr_ledge")
local parts_that_glass_cuts = { "hand_l", "hand_r", "arm_l", "arm_r", "leg_l", "leg_r", "torso" }
local parts_that_a_fall_hurts = { "hand_l", "hand_r", "leg_l", "leg_r" }

-- Moves of a jump without traits, wounds and clothes.
local base_moves = 200
local min_strength = 4
-- Share of the stamina that running for as long takes, in percent.
local stamina_percent = 14

---@param id string
---@return BodyPartTypeIntId
local part = function(id) return BodyPartTypeId.new(id):int_id() end

---@return integer
function Character:get_jump_stamina_cost()
  local burn = gapi.get_option_int("PLAYER_BASE_STAMINA_BURN_RATE") * self:run_cost(base_moves)
  local base_cost = (burn * stamina_percent + 99) // 100
  local carried = self:weight_carried():to_gram()
  local capacity = math.max(1, self:get_weight_capacity() // 1000)
  local load = math.max(0, math.min(100, carried * 100 // capacity))
  return (base_cost * (100 + load) + 99) // 100
end

---Why the user cannot jump at all, or nil if they can.
---@return { type: MsgType, text: string }?
function Character:get_jump_problem()
  if self:get_str() < min_strength then
    return { type = MsgType.warning, text = locale.gettext("You are too weak to jump over an obstacle.") }
  end
  if self:get_stamina() < self:get_jump_stamina_cost() then
    return { type = MsgType.warning, text = locale.gettext("You're too exhausted to jump over an obstacle.") }
  end
  if self:get_working_leg_count() < 2 then
    return { type = MsgType.bad, text = locale.gettext("You need two functional legs to jump.") }
  end
  if self:is_mounted() then
    return { type = MsgType.warning, text = locale.gettext("Your steed cannot jump this far.") }
  end
  if gapi.get_map():has_flag_at("DEEP_WATER", self:get_pos_ms()) and not self:has_trait(trait_fish) then
    return { type = MsgType.warning, text = locale.gettext("You cannot jump from water.") }
  end
  for _, effect in ipairs(binding_effects) do
    if self:has_effect(effect) then
      return { type = MsgType.bad, text = locale.gettext("You can't jump in your current state!") }
    end
  end
  if self:has_effect(effect_downed) or self:get_movement_mode() == CharacterMoveMode.prone then
    return { type = MsgType.bad, text = locale.gettext("You need to stand up in order to jump!") }
  end
end

---@param pos TripointBubMs
---@return TripointBubMs
function Character:get_jump_landing(pos) return pos + (pos - self:get_pos_ms()) end

---Whether the user would break the window on a tile to get through.
---@param pos TripointBubMs
---@return boolean
function Character:breaks_window_at(pos)
  local map = gapi.get_map()
  return map:has_flag_at("WINDOW", pos) and map:can_bash_open(pos, self:get_str())
end

---Whether the way over a tile is free for the user, and something can be landed on.
---@param pos TripointBubMs
---@return boolean
function Character:has_free_jump_over(pos)
  local map = gapi.get_map()
  local start = self:get_pos_ms()
  if pos == start or pos.z ~= start.z or coords.square_dist(pos, start) ~= 1 then return false end
  if not map:is_passable(pos) and not map:has_flag_at("CLIMB_SIMPLE", pos) and not self:breaks_window_at(pos) then
    return false
  end
  local blocker = gapi.get_creature_at(pos)
  if blocker and blocker:get_size() >= self:get_size() then return false end

  local landing = self:get_jump_landing(pos)
  if gapi.get_creature_at(landing) then return false end
  if map:is_passable(landing) then return true end
  return map:get_trap_at(landing):str_id() == trap_ledge
    and map:can_fly_between(landing, landing + TripointRelMs.new(0, 0, -1))
end

---Whether the user can jump over a tile.
---@param params ExamineParams
---@return boolean
local can_jump = function(params) return params.user:get_jump_problem() == nil and params.user:has_free_jump_over(params.pos) end

---Whether the user gets past sharp edges unhurt.
---@return boolean
function Character:avoids_cut()
  return one_in(3)
    or gapi.x_in_y(1 + self.dex_cur / 2, 40)
    or (self:mutation_value("movecost_obstacle_modifier") <= 0.5 and not one_in(4))
    or (self:has_trait(trait_thick_skin) and one_in(8))
end

---@param window string Name of the window.
function Character:cut_on_glass(window)
  local bare = {} ---@type BodyPartTypeIntId[]
  for _, id in ipairs(parts_that_glass_cuts) do
    if not self:wearing_something_on(part(id)) then table.insert(bare, part(id)) end
  end
  if #bare == 0 or self:avoids_cut() then return end
  local cut = assert(bare[gapi.rng(1, #bare)])
  if self:hurt_part({ part = cut, type = DamageType.DT_CUT, amount = gapi.rng(1, 10) }) <= 0 then return end
  local text = locale.gettext("You smash through the %1$s and cut your %2$s on the broken glass!")
  gapi.add_msg(MsgType.bad, common.fill(text, window, gapi.wounded_part_name(cut)))
end

---@param pos TripointBubMs
function Character:cut_on_edges(pos)
  local map = gapi.get_map()
  if not map:has_flag_at("SHARP", pos) or map:get_vehicle_at(pos) or self:avoids_cut() then return end
  local cut = self:get_random_body_part(false)
  if self:hurt_part({ part = cut, type = DamageType.DT_CUT, amount = gapi.rng(1, 10) }) <= 0 then return end
  local edge = map:has_ter_flag_at("SHARP", pos) and map:ter_name_at(pos) or map:furn_name_at(pos)
  local text = locale.gettext("You cut your %1$s on the %2$s as you leap over it!")
  gapi.add_msg(MsgType.bad, common.fill(text, gapi.wounded_part_name(cut), edge))
  if one_in(2) and not self:is_immune_effect(effect_bleed) then
    self:add_effect(effect_bleed, TimeDuration.from_seconds(gapi.rng(120, 300)), cut:str_id())
  end
end

---Whether the user catches a foot on what they jump over.
---@return boolean
function Character:stumbles_in_jump()
  if self:has_trait(trait_parkour) then return false end
  local agility = self.dex_cur
  if self:has_trait(trait_bad_knees) then agility = agility // 2 end
  local modifier = self:mutation_value("movecost_obstacle_modifier")
  if modifier ~= 0 then agility = math.floor(agility / modifier) end
  return one_in(math.max(1, agility))
end

---Whether the avatar goes on although it would land on something dangerous. Others do not ask.
---@param landing TripointBubMs
---@return boolean
function Character:accepts_landing(landing)
  return not self:is_avatar()
    or gapi.get_option("DANGEROUS_TERRAIN_WARNING_PROMPT") == "IGNORE"
    or gapi.confirm_dangerous_tile(landing, locale.gettext("Really jump into %s?"))
end

---Breaks the window on a tile. Returns whether that made a way through.
---@param pos TripointBubMs
---@return boolean
function Character:smash_window_at(pos)
  local map = gapi.get_map()
  local strength = math.max(1, self:get_str())
  return map:bash_tile({ pos = pos, strength = strength, by_player = self:is_avatar() }) and map:is_passable(pos)
end

---Jumps over an adjacent tile.
---@param pos TripointBubMs
function Character:jump_over(pos)
  local map = gapi.get_map()
  if self.in_vehicle and not self:can_fly() then
    if not gapi.query_yn(locale.gettext("Do you really want to jump off the vehicle?")) then return end
  end
  local problem = self:get_jump_problem()
  if problem then
    if self:is_avatar() then gapi.add_msg(problem.type, problem.text) end
    return
  end
  if not self:has_free_jump_over(pos) then return end
  local landing = self:get_jump_landing(pos)
  if not self:accepts_landing(landing) then return end
  if self.in_vehicle then map:unboard_vehicle_at(self:get_pos_ms()) end

  local has_furniture = map:furn_id_at(pos) ~= "f_null"
  local obstacle = has_furniture and map:furn_name_at(pos) or map:ter_name_at(pos)
  local window = self:breaks_window_at(pos)
  local question = string.format(locale.gettext("Crash through the %s?"), obstacle)
  if window and self:is_avatar() and not gapi.query_yn(question) then return end

  local fell = (has_furniture or map:has_flag_at("WINDOW", pos)) and self:stumbles_in_jump()
  local stamina = self:get_jump_stamina_cost()
  self:mod_moves(-self:run_cost(base_moves))
  self:burn_stamina(stamina)
  if window then
    if not self:smash_window_at(pos) then
      local text = locale.gettext("You fail to crash through the %s.")
      return gapi.add_msg(MsgType.warning, string.format(text, obstacle))
    end
    gapi.add_msg(MsgType.info, string.format(locale.gettext("You crash through the %s."), obstacle))
    self:cut_on_glass(obstacle)
  else
    gapi.add_msg(MsgType.info, locale.gettext("You leap across."))
    self:cut_on_edges(pos)
  end
  self:set_pos_ms(landing)
  if fell then
    local text = locale.gettext("You misjudge the leap past %s and crash to the ground.")
    gapi.add_msg(MsgType.bad, string.format(text, obstacle))
    for _, id in ipairs(parts_that_a_fall_hurts) do
      self:hurt_part({ part = part(id), type = DamageType.DT_BASH, amount = gapi.rng(1, 2) })
    end
    self:force_effect(effect_downed, TimeDuration.from_turns(gapi.rng(2, 3)))
  end
  map:trigger_trap_under(self, false)
end

---Jumps over a tile. Asks for the tile if it is the one that the user stands on.
---@param params ExamineParams
local jump_over_tile = function(params)
  local user, pos = params.user, params.pos
  if pos ~= user:get_pos_ms() then return user:jump_over(pos) end
  local problem = user:get_jump_problem()
  if problem then return gapi.add_msg(problem.type, problem.text) end
  local target = gapi.choose_adjacent_highlight(
    locale.gettext("Jump across where?"),
    locale.gettext("There is no adjacent tile you can jump across."),
    function(tile) return user:has_free_jump_over(tile) end
  )
  if target then user:jump_over(target) end
end

return { jump_over_tile = jump_over_tile, can_jump = can_jump }
