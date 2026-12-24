-- Examine actions of plants: harvest, forage, sow and fertilize.

local common = require("lua/examine_common")
local set_furn, set_ter, one_in = common.set_furn, common.set_ter, common.one_in
local look = common.look

local skill_survival = SkillId.new("survival")
local quality_dig = QualityId.new("DIG")
local flag_can_plant_underground = JsonFlagId.new("CAN_PLANT_UNDERGROUND")
local trait_mycus = MutationBranchId.new("THRESH_MYCUS")
local trait_marloss = MutationBranchId.new("THRESH_MARLOSS")
local trait_dependent = MutationBranchId.new("M_DEPENDENT")

local examine = {}

---Whether AUTO_FORAGING harvests on its own with one of these settings.
---@param settings string[]
---@return boolean
local forages_alone = function(settings)
  if not gapi.get_option_bool("AUTO_FEATURES") then return false end
  local setting = gapi.get_option("AUTO_FORAGING")
  for _, wanted in ipairs(settings) do
    if setting == wanted then return true end
  end
  return false
end

---Drinks the nectar of a flower. Returns false if the user cannot or is not hungry.
---@return boolean
function Character:drink_nectar()
  local nectar = gapi.create_item(ItypeId.new("nectar"), 1)
  if not self:can_drink_nectar(nectar) then return false end
  self:mod_moves(-3000)
  gapi.add_msg(locale.gettext("You drink some nectar."))
  self:eat(nectar)
  return true
end

---Takes what a plant gives in this season. Returns whether that used the plant up.
---@param opts { params: ExamineParams, nectar: boolean?, alone: boolean? } `alone` harvests without a question.
---@return boolean
local pick_harvest = function(opts)
  local params = opts.params
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local entries = map:get_harvest_at(pos)
  if #entries == 0 then
    if not opts.alone and user:is_avatar() then
      gapi.add_msg(MsgType.info, locale.gettext("Nothing can be harvested from this currently."))
    end
    if user:is_examining_by_choice() then look(params) end
    return false
  end
  -- Without a harvest there is no nectar either.
  if opts.nectar and user:drink_nectar() then return false end

  local name = map:furn_id_at(pos) ~= "f_null" and map:furn_name_at(pos) or map:ter_name_at(pos)
  if user:is_avatar() and not opts.alone and not gapi.query_yn(string.format(locale.gettext("Pick %s?"), name)) then
    look(params)
    return false
  end

  local survival = user:get_skill_level(skill_survival)
  local got_anything = false
  for _, entry in ipairs(entries) do
    local least = entry:base_min() + survival * entry:scale_min()
    local most = entry:base_max() + survival * entry:scale_max()
    local count = math.min(entry.max, math.floor(gapi.rng_float(least, most) + 0.5))
    local item = entry:get_item()
    if item and count >= 1 then
      got_anything = true
      for _ = 1, count do
        user:take_harvest({ id = item:str(), drop = entry.no_auto_pickup })
      end
    end
  end
  if not got_anything and user:is_avatar() then
    gapi.add_msg(MsgType.bad, locale.gettext("You couldn't harvest anything."))
  end

  -- Intelligence limits what foraging can teach. An empty plant teaches as much as a full one.
  local max_skill = user.int_cur // 2 + 1
  user:practice(skill_survival, gapi.rng(1, 2 * max_skill), max_skill, false)
  user:mod_moves(-100 * gapi.rng(5, 15))
  return true
end

---@param opts { settings: string[], nectar: boolean? } `settings` of AUTO_FORAGING pick it without a question.
---@return fun(params: ExamineParams)
local furniture_harvest = function(opts)
  return function(params)
    if not pick_harvest({ params = params, nectar = opts.nectar, alone = forages_alone(opts.settings) }) then return end
    local map = gapi.get_map()
    map:set_furn_at(params.pos, map:get_furn_at(params.pos):obj().transforms_into:int_id())
  end
end

---@param params ExamineParams
local change_terrain = function(params)
  local map = gapi.get_map()
  map:set_ter_at(params.pos, map:get_ter_at(params.pos):obj().transforms_into:int_id())
end

---@param opts { settings: string[], nectar: boolean? } `settings` of AUTO_FORAGING pick it without a question.
---@return fun(params: ExamineParams)
local terrain_harvest = function(opts)
  return function(params)
    if pick_harvest({ params = params, nectar = opts.nectar, alone = forages_alone(opts.settings) }) then
      change_terrain(params)
    end
  end
end

examine.harvest_furn = furniture_harvest({ settings = { "flowers", "both" } })
examine.harvest_furn_nectar = furniture_harvest({ settings = { "flowers", "both" }, nectar = true })
examine.harvest_ter = terrain_harvest({ settings = { "flowers", "trees", "both" } })
examine.harvest_ter_nectar = terrain_harvest({ settings = { "flowers", "bushes", "trees", "both" }, nectar = true })

---@param params ExamineParams
examine.tree_hickory = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  if pick_harvest({ params = params }) then change_terrain(params) end
  if not user:has_quality(quality_dig) then
    if user:is_avatar() then gapi.add_msg(MsgType.info, locale.gettext("You have no tool to dig with…")) end
    return
  end
  local question = string.format(locale.gettext("Dig up %s?  This kills the tree!"), map:ter_name_at(pos))
  if user:is_avatar() and not gapi.query_yn(question) then return end

  local survival = user:get_skill_level(skill_survival)
  map:spawn_items({
    pos = user:get_pos_ms(),
    item = ItypeId.new("hickory_root"),
    count = gapi.rng(1, 3 + survival),
  })
  set_ter(pos, "t_tree_hickory_dead")
  user:mod_moves(-(2000 // (survival + 1) + 100))
end

---Puts fruits of a fungal plant at the feet of the user.
---@param opts { item: string, count: integer }
function Character:receive_fruits(opts)
  gapi
    .get_map()
    :spawn_items({ pos = self:get_pos_ms(), item = ItypeId.new(opts.item), count = opts.count })
end

---Picks the fruits of a fungal plant, and leaves the terrain `left`.
---@param opts { params: ExamineParams, item: string, left: string }
local pick_fruits = function(opts)
  local params = opts.params
  local user = params.user
  local alone = forages_alone({ "bushes", "trees", "flowers", "both" })
  local question = string.format(locale.gettext("Harvest the %s?"), gapi.get_map():ter_name_at(params.pos))
  if user:is_avatar() and not alone and not gapi.query_yn(question) then return look(params) end
  local survival = user:get_skill_level(skill_survival)
  user:practice(skill_survival, 6, 99, false)
  local base = gapi.rng(2, 5)
  user:receive_fruits({ item = opts.item, count = math.min(12, gapi.rng(base, base + survival // 2)) })
  set_ter(params.pos, opts.left)
end

---@param params ExamineParams
examine.shrub_marloss = function(params)
  local user = params.user
  if user:has_trait(trait_mycus) then
    pick_fruits({ params = params, item = "mycus_fruit", left = "t_shrub_fungal" })
  elseif user:has_trait(trait_marloss) then
    user:receive_fruits({ item = "mycus_fruit", count = 1 })
    set_ter(params.pos, "t_fungus")
    gapi.add_msg(MsgType.info, locale.gettext("The shrub offers up a fruit, then crumbles into a fungal bed."))
  else
    pick_fruits({ params = params, item = "marloss_berry", left = "t_shrub_fungal" })
  end
end

---@param params ExamineParams
examine.tree_marloss = function(params)
  local user = params.user
  if user:has_trait(trait_mycus) then
    pick_fruits({ params = params, item = "mycus_fruit", left = "t_tree_fungal" })
    -- Who depends on the Mycus for food has a better chance to stay fed.
    if user:has_trait(trait_dependent) and one_in(3) then
      gapi.add_msg(
        MsgType.info,
        locale.gettext("We have located a particularly vital nutrient deposit underneath this location.")
      )
      gapi.add_msg(MsgType.good, locale.gettext("Additional nourishment is available."))
      set_ter(params.pos, "t_marloss_tree")
    end
  elseif user:has_trait(trait_marloss) then
    user:receive_fruits({ item = "mycus_fruit", count = 1 })
    set_ter(params.pos, "t_tree_fungal")
    gapi.add_msg(MsgType.info, locale.gettext("The tree offers up a fruit, then shrivels into a fungal tree."))
  else
    pick_fruits({ params = params, item = "marloss_berry", left = "t_tree_fungal" })
  end
end

---@param params ExamineParams
examine.shrub_wildveggies = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  local name = map:ter_name_at(pos)
  -- Something here may be more interesting than the shrub.
  local hides_something = map:has_items_at(pos)
    or map:get_vehicle_at(pos)
    or not map:get_trap_at(pos):obj():is_null()
    or gapi.get_creature_at(pos)
  if hides_something and not gapi.query_yn(string.format(locale.gettext("Forage through %s?"), name)) then
    return look(params)
  end
  gapi.add_msg(string.format(locale.gettext("You forage through the %s."), name))
  local perception = user:get_per()
  local moves = 100000 // (2 * user:get_skill_level(skill_survival) + 5)
  user:start_tile_activity({
    type = ActivityTypeId.new("ACT_FORAGE"),
    moves = moves // gapi.rng(math.max(4, perception), 4 + perception * 2),
    pos = pos,
    auto_resume = true,
  })
end

---@param params { user: Character, pos: TripointBubMs }
examine.fungus = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  gapi.add_msg(string.format(locale.gettext("The %s crumbles into spores!"), map:furn_name_at(pos)))
  map:release_spores_at(pos, user)
  set_furn(pos, "f_null")
  user:mod_moves(-50)
end

---@param params ExamineParams
examine.dirtmound = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  if not gapi.is_warm_enough_to_plant(gapi.get_avatar():get_pos_ms()) then
    return gapi.add_msg(MsgType.info, locale.gettext("It is too cold to plant anything now."))
  end
  local seeds = user:items_with(function(item) return item:is_seed() end)
  if #seeds == 0 then return gapi.add_msg(MsgType.info, locale.gettext("You have no seeds to plant.")) end
  if map:has_items_at(pos) then return gapi.add_msg(locale.gettext("Something's lying there…")) end

  local seed = gapi.choose_seed(seeds)
  if not seed then return gapi.add_msg(locale.gettext("You saved your seeds for later.")) end
  -- Regular plants grow underground if something heats the place.
  if
    not seed:obj():has_flag(flag_can_plant_underground)
    and pos.z < 0
    and map:get_temperature_c(pos) < 10
  then
    return gapi.add_msg(locale.gettext("It's too cold down here to plant this type of seed underground."))
  end
  if not map:has_flag_at(seed:obj():slot_seed().required_terrain_flag, pos) then
    return gapi.add_msg(locale.gettext("This type of seed can not be planted in this location."))
  end
  user:plant_seed(pos, seed)
end

---@param params ExamineParams
examine.aggie_plant = function(params)
  local user, pos = params.user, params.pos
  local map = gapi.get_map()
  -- Fertilizer may lie there too.
  local items = map:get_items_at(pos):items()
  local seed ---@type Item?
  for _, item in ipairs(items) do
    if item:is_seed() then
      seed = item
      break
    end
  end
  if not seed then
    gdebug.debugmsg(string.format("Missing seed for plant at %s", tostring(pos)))
    map:clear_items_at(pos)
    return set_furn(pos, "f_null")
  end

  local name = seed:get_type():obj():slot_seed():get_plant_name(1)
  if map:has_furn_flag_at("GROWTH_HARVEST", pos) then
    if gapi.query_yn(string.format(locale.gettext("Harvest the %s?"), name)) then user:harvest_crop(pos) end
    return
  end
  if #items > 1 then
    return gapi.add_msg(
      MsgType.info,
      string.format(locale.gettext("This %s has already been fertilized."), name)
    )
  end
  local fertilizer = user:choose_fertilizer(name)
  if fertilizer then user:fertilize_crop(pos, fertilizer) end
end

return examine
