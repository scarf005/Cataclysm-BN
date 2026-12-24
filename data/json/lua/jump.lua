-- The jump over an adjacent tile: from the jump command and from the menu of a ledge.

local common = require("lua/examine_common")
local one_in, furn_at = common.one_in, common.furn_at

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

---@param user Character
---@return integer
local get_stamina_cost = function(user)
  local burn = gapi.get_option_int("PLAYER_BASE_STAMINA_BURN_RATE") * user:run_cost(base_moves)
  local base_cost = (burn * stamina_percent + 99) // 100
  local carried = user:weight_carried():to_gram()
  local capacity = math.max(1, user:get_weight_capacity() // 1000)
  local load = math.max(0, math.min(100, carried * 100 // capacity))
  return (base_cost * (100 + load) + 99) // 100
end

---Why the user cannot jump at all, or nil if they can.
---@param user Character
---@return { type: MsgType, text: string }?
local get_problem = function(user)
  if user:get_str() < min_strength then
    return { type = MsgType.warning, text = locale.gettext("You are too weak to jump over an obstacle.") }
  end
  if user:get_stamina() < get_stamina_cost(user) then
    return { type = MsgType.warning, text = locale.gettext("You're too exhausted to jump over an obstacle.") }
  end
  if user:get_working_leg_count() < 2 then
    return { type = MsgType.bad, text = locale.gettext("You need two functional legs to jump.") }
  end
  if user:is_mounted() then
    return { type = MsgType.warning, text = locale.gettext("Your steed cannot jump this far.") }
  end
  if gapi.get_map():has_flag_at("DEEP_WATER", user:get_pos_ms()) and not user:has_trait(trait_fish) then
    return { type = MsgType.warning, text = locale.gettext("You cannot jump from water.") }
  end
  for _, effect in ipairs(binding_effects) do
    if user:has_effect(effect) then
      return { type = MsgType.bad, text = locale.gettext("You can't jump in your current state!") }
    end
  end
  if user:has_effect(effect_downed) or user:get_movement_mode() == CharacterMoveMode.prone then
    return { type = MsgType.bad, text = locale.gettext("You need to stand up in order to jump!") }
  end
end

---@param user Character
---@param pos TripointBubMs
---@return TripointBubMs
local get_landing = function(user, pos) return pos + (pos - user:get_pos_ms()) end

---Whether the user would break the window on a tile to get through.
---@param user Character
---@param pos TripointBubMs
---@return boolean
local breaks_window = function(user, pos)
  local map = gapi.get_map()
  return map:has_flag_at("WINDOW", pos) and map:can_bash_open(pos, user:get_str())
end

---Whether the way over a tile is free for the user, and something can be landed on.
---@param user Character
---@param pos TripointBubMs
---@return boolean
local is_way_free = function(user, pos)
  local map = gapi.get_map()
  local start = user:get_pos_ms()
  if pos == start or pos.z ~= start.z or coords.square_dist(pos, start) ~= 1 then return false end
  if not map:is_passable(pos) and not map:has_flag_at("CLIMB_SIMPLE", pos) and not breaks_window(user, pos) then
    return false
  end
  local blocker = gapi.get_creature_at(pos)
  if blocker and blocker:get_size() >= user:get_size() then return false end

  local landing = get_landing(user, pos)
  if gapi.get_creature_at(landing) then return false end
  if map:is_passable(landing) then return true end
  return map:get_trap_at(landing):str_id() == trap_ledge
    and map:can_fly_between(landing, landing + TripointRelMs.new(0, 0, -1))
end

---Whether the user can jump over a tile.
---@param params ExamineParams
---@return boolean
local can_jump = function(params) return get_problem(params.user) == nil and is_way_free(params.user, params.pos) end

---Whether the user gets past sharp edges unhurt.
---@param user Character
---@return boolean
local avoids_cut = function(user)
  return one_in(3)
    or gapi.x_in_y(1 + user.dex_cur / 2, 40)
    or (user:mutation_value("movecost_obstacle_modifier") <= 0.5 and not one_in(4))
    or (user:has_trait(trait_thick_skin) and one_in(8))
end

---Hurts a body part. Returns whether that got through the clothes.
---@param user Character
---@param opts { part: BodyPartTypeIntId, type: DamageType, amount: integer }
---@return boolean
local hurt = function(user, opts)
  local damage = DamageInstance.new()
  damage:add_damage(opts.type, opts.amount, 0, 1, 1)
  return user:deal_damage(nil, opts.part, damage):total_damage() > 0
end

---@param user Character
---@param window string Name of the window.
local cut_on_glass = function(user, window)
  local bare = {} ---@type BodyPartTypeIntId[]
  for _, id in ipairs(parts_that_glass_cuts) do
    if not user:wearing_something_on(part(id)) then table.insert(bare, part(id)) end
  end
  if #bare == 0 or avoids_cut(user) then return end
  local cut = assert(bare[gapi.rng(1, #bare)])
  if not hurt(user, { part = cut, type = DamageType.DT_CUT, amount = gapi.rng(1, 10) }) then return end
  local text = locale.gettext("You smash through the %1$s and cut your %2$s on the broken glass!")
  gapi.add_msg(MsgType.bad, common.fill(text, window, gapi.wounded_part_name(cut)))
end

---@param user Character
---@param pos TripointBubMs
local cut_on_edges = function(user, pos)
  local map = gapi.get_map()
  if not map:has_flag_at("SHARP", pos) or map:get_vehicle_at(pos) or avoids_cut(user) then return end
  local cut = user:get_random_body_part(false)
  if not hurt(user, { part = cut, type = DamageType.DT_CUT, amount = gapi.rng(1, 10) }) then return end
  local edge = map:has_ter_flag_at("SHARP", pos) and common.ter_name(map, pos) or common.furn_name(map, pos)
  local text = locale.gettext("You cut your %1$s on the %2$s as you leap over it!")
  gapi.add_msg(MsgType.bad, common.fill(text, gapi.wounded_part_name(cut), edge))
  if one_in(2) and not user:is_immune_effect(effect_bleed) then
    user:add_effect(effect_bleed, TimeDuration.from_seconds(gapi.rng(120, 300)), cut:str_id())
  end
end

---Whether the user catches a foot on what they jump over.
---@param user Character
---@return boolean
local stumbles = function(user)
  if user:has_trait(trait_parkour) then return false end
  local agility = user.dex_cur
  if user:has_trait(trait_bad_knees) then agility = agility // 2 end
  local modifier = user:mutation_value("movecost_obstacle_modifier")
  if modifier ~= 0 then agility = math.floor(agility / modifier) end
  return one_in(math.max(1, agility))
end

---Whether the avatar goes on although it would land on something dangerous. Others do not ask.
---@param user Character
---@param landing TripointBubMs
---@return boolean
local accepts_landing = function(user, landing)
  return not user:is_avatar()
    or gapi.get_option("DANGEROUS_TERRAIN_WARNING_PROMPT") == "IGNORE"
    or gapi.confirm_dangerous_tile(landing, locale.gettext("Really jump into %s?"))
end

---Breaks the window on a tile. Returns whether that made a way through.
---@param user Character
---@param pos TripointBubMs
---@return boolean
local smash_window = function(user, pos)
  local map = gapi.get_map()
  local strength = math.max(1, user:get_str())
  return map:bash_tile({ pos = pos, strength = strength, by_player = user:is_avatar() }) and map:is_passable(pos)
end

---Jumps over an adjacent tile.
---@param user Character
---@param pos TripointBubMs
local jump_over = function(user, pos)
  local map = gapi.get_map()
  if user.in_vehicle and not user:can_fly() then
    if not gapi.query_yn(locale.gettext("Do you really want to jump off the vehicle?")) then return end
  end
  local problem = get_problem(user)
  if problem then
    if user:is_avatar() then gapi.add_msg(problem.type, problem.text) end
    return
  end
  if not is_way_free(user, pos) then return end
  local landing = get_landing(user, pos)
  if not accepts_landing(user, landing) then return end
  if user.in_vehicle then map:unboard_vehicle_at(user:get_pos_ms()) end

  local has_furniture = furn_at(map, pos) ~= "f_null"
  local obstacle = has_furniture and common.furn_name(map, pos) or common.ter_name(map, pos)
  local window = breaks_window(user, pos)
  local question = string.format(locale.gettext("Crash through the %s?"), obstacle)
  if window and user:is_avatar() and not gapi.query_yn(question) then return end

  local fell = (has_furniture or map:has_flag_at("WINDOW", pos)) and stumbles(user)
  local stamina = get_stamina_cost(user)
  user:mod_moves(-user:run_cost(base_moves))
  user:burn_stamina(stamina)
  if window then
    if not smash_window(user, pos) then
      local text = locale.gettext("You fail to crash through the %s.")
      return gapi.add_msg(MsgType.warning, string.format(text, obstacle))
    end
    gapi.add_msg(MsgType.info, string.format(locale.gettext("You crash through the %s."), obstacle))
    cut_on_glass(user, obstacle)
  else
    gapi.add_msg(MsgType.info, locale.gettext("You leap across."))
    cut_on_edges(user, pos)
  end
  user:set_pos_ms(landing)
  if fell then
    local text = locale.gettext("You misjudge the leap past %s and crash to the ground.")
    gapi.add_msg(MsgType.bad, string.format(text, obstacle))
    for _, id in ipairs(parts_that_a_fall_hurts) do
      hurt(user, { part = part(id), type = DamageType.DT_BASH, amount = gapi.rng(1, 2) })
    end
    user:force_effect(effect_downed, TimeDuration.from_turns(gapi.rng(2, 3)))
  end
  map:trigger_trap_under(user, false)
end

---Jumps over a tile. Asks for the tile if it is the one that the user stands on.
---@param params ExamineParams
local jump_over_tile = function(params)
  local user, pos = params.user, params.pos
  if pos ~= user:get_pos_ms() then return jump_over(user, pos) end
  local problem = get_problem(user)
  if problem then return gapi.add_msg(problem.type, problem.text) end
  local target = gapi.choose_adjacent_highlight(
    locale.gettext("Jump across where?"),
    locale.gettext("There is no adjacent tile you can jump across."),
    function(tile) return is_way_free(user, tile) end
  )
  if target then jump_over(user, target) end
end

return { jump_over_tile = jump_over_tile, can_jump = can_jump }
