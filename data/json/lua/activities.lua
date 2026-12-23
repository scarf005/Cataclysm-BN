-- Ends of the activities that name one of these keys as `on_finish` in player_activities.jsonc.

local effect_sheared = EffectTypeId.new("sheared")
local effect_tied = EffectTypeId.new("tied")
local flag_forage_hallu = JsonFlagId.new("FORAGE_HALLU")
local flag_forage_poison = JsonFlagId.new("FORAGE_POISON")
local flag_hidden_hallu = JsonFlagId.new("HIDDEN_HALLU")
local flag_hidden_poison = JsonFlagId.new("HIDDEN_POISON")
local item_wool_staple = ItypeId.new("wool_staple")
local morale_haircut = MoraleTypeDataId.new("morale_haircut")
local morale_shave = MoraleTypeDataId.new("morale_shave")
local skill_survival = SkillId.new("survival")

-- An average sheep gives about 10 pounds of wool.
local wool_per_sheep = 22

-- By season_index: spring, summer, autumn, winter.
local forage_seasons = { [0] = "spring", "summer", "autumn", "winter" }

---@param chance integer
---@return boolean
local one_in = function(chance) return gapi.rng(0, chance - 1) == 0 end

---@param opts { user: Character, text: string, morale: MoraleTypeDataId, bonus: integer, hours: integer }
local groom = function(opts)
  if opts.user:is_avatar() then gapi.add_msg(opts.text) end
  opts.user:add_morale(
    opts.morale,
    opts.bonus,
    opts.bonus,
    TimeDuration.from_hours(opts.hours),
    TimeDuration.from_minutes(3),
    false,
    nil
  )
end

---The animal that the activity works on.
---@param params LuaActivityCallbackParams
---@return Monster?
local get_animal = function(params) return params.pos and gapi.get_monster_at(gapi.get_map():abs_to_bub(params.pos)) end

---Frees an animal that was tied only for this activity.
---@param params LuaActivityCallbackParams
---@param animal Monster
local untie = function(params, animal)
  if params.activity.str_values[1] == "temp_tie" then animal:remove_effect(effect_tied) end
end

---Puts the items of a group at the feet of the forager.
---@param user Character
---@param group string
---@return Item[]
local find_items = function(user, group)
  local found = gapi.get_map():create_item_group_at(user:get_pos_ms(), group)
  for _, item in ipairs(found) do
    gapi.add_msg(MsgType.good, string.format(locale.gettext("You found: %s!"), item:tname(1, true, 0)))
  end
  return found
end

---@param item Item
local spoil_forage = function(item)
  if item:has_flag(flag_forage_poison) and one_in(10) then
    item:set_flag(flag_hidden_poison)
    item.poison = gapi.rng(2, 7)
  end
  if item:has_flag(flag_forage_hallu) and not item:has_flag(flag_hidden_poison) and one_in(10) then
    item:set_flag(flag_hidden_hallu)
  end
end

local activities = {}

---@param params LuaActivityCallbackParams
activities.SHAVE_FINISH = function(params)
  groom({
    user = params.user,
    text = locale.gettext("You open up your kit and shave."),
    morale = morale_shave,
    bonus = 8,
    hours = 4,
  })
end

---@param params LuaActivityCallbackParams
activities.HAIRCUT_FINISH = function(params)
  groom({
    user = params.user,
    text = locale.gettext("You give your hair a trim."),
    morale = morale_haircut,
    bonus = 3,
    hours = 8,
  })
end

---@param params LuaActivityCallbackParams
activities.FORAGE_FINISH = function(params)
  local user = params.user
  local map = gapi.get_map()
  local bush = map:abs_to_bub(params.pos)
  -- The forager may have been moved away from the bush.
  if user:get_pos_ms():square_dist(bush) > 1 then return end

  local season = forage_seasons[gapi.current_turn():season_index()]
  local roll = gapi.rng(1, 100)
  map:set_ter_at(bush, TerId.new("t_underbrush_harvested_" .. season):int_id())

  local found_something = false
  -- Survival helps more than perception. Both also shorten the search.
  if roll < user:get_skill_level(skill_survival) * 3 + user:get_per() - 2 then
    for _, item in ipairs(find_items(user, "forage_" .. season)) do
      spoil_forage(item)
      found_something = true
    end
  end
  if one_in(10) and #find_items(user, "trash_forest") > 0 then found_something = true end
  if not found_something then gapi.add_msg(locale.gettext("You didn't find anything.")) end

  -- Intelligence limits what foraging can teach. An empty bush teaches as much as a full one.
  local max_skill = user:get_int() // 2 + 1
  user:practice(skill_survival, gapi.rng(1, 2 * max_skill), max_skill, false)
end

---@param params LuaActivityCallbackParams
activities.SHEAR_FINISH = function(params)
  local shears = params.activity.targets[1]
  local animal = get_animal(params)
  if not shears or not animal then
    gdebug.log_error("shearing: the shears or the animal are gone")
    return
  end

  local map = gapi.get_map()
  for _ = 1, wool_per_sheep do
    map:create_item_at(params.user:get_pos_ms(), item_wool_staple, -1)
  end
  animal:add_effect(effect_sheared, gapi.season_length())
  untie(params, animal)

  local shears_type = shears:get_type():obj()
  if shears_type:can_have_charges() then params.user:consume_charges(shears, shears_type:charges_to_use()) end
end

---@param params LuaActivityCallbackParams
activities.MILK_FINISH = function(params)
  local animal = get_animal(params)
  if not animal then
    gdebug.log_error("milking: the animal is gone")
    return
  end

  -- An animal that gives milk has only the milk as ammo.
  for milk in pairs(animal:get_type():obj():starting_ammo()) do
    local charges = animal:get_ammo(milk) or 0
    if charges <= 0 then break end
    local left = gapi.handle_liquid(gapi.create_item(milk, charges))
    animal:set_ammo(milk, left)
    if left == 0 then gapi.add_msg(string.format(locale.gettext("The %s's udders run dry."), animal:get_name())) end
    break
  end
  untie(params, animal)
end

return activities
