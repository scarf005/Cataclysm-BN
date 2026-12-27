-- Uses of items that start work on the user or on what lies at their feet, and of the linkages that
-- make ammo belts, by the id that items name in `use_action`.

require("lua/lib/methods")
local fill = require("lua/iuse/helpers").fill

local activity_hand_crank = ActivityTypeId.new("ACT_HAND_CRANK")
local activity_make_zlave = ActivityTypeId.new("ACT_MAKE_ZLAVE")
local activity_train = ActivityTypeId.new("ACT_TRAIN_SKILL")
local activity_vibe = ActivityTypeId.new("ACT_VIBE")
local flag_pred1 = JsonTraitFlagId.new("PRED1")
local flag_pred2 = JsonTraitFlagId.new("PRED2")
local flag_pred3 = JsonTraitFlagId.new("PRED3")
local flag_pred4 = JsonTraitFlagId.new("PRED4")
local flag_pseudo = JsonFlagId.new("PSEUDO")
local flag_recharge = JsonFlagId.new("RECHARGE")
local material_flesh = MaterialTypeId.new("flesh")
local morale_mutilate = MoraleTypeDataId.new("morale_mutilate_corpse")
local skill_firstaid = SkillId.new("firstaid")
local skill_survival = SkillId.new("survival")
local species_human = SpeciesTypeId.new("HUMAN")
local species_zombie = SpeciesTypeId.new("ZOMBIE")
local trait_pacifist = MutationBranchId.new("PACIFIST")
local trait_psychopath = MutationBranchId.new("PSYCHOPATH")
local trait_sapiovore = MutationBranchId.new("SAPIOVORE")
local breathing_traits = { MutationBranchId.new("GILLS"), MutationBranchId.new("GILLS_CEPH") }
local breathing_gear = {
  ItypeId.new("rebreather_on"),
  ItypeId.new("rebreather_xl_on"),
  ItypeId.new("mask_h20survivor_on"),
}

local dead_tired = 383
local moves_per_turn = 100

local uses = {}

---@param params ItemUseParams
local ma_manual = function(params)
  local id = params.item:get_type()
  local kind = id:obj()
  if kind:can_use("MA_MANUAL") then
    local book = kind:slot_book()
    local style = book and book.martial_art
    if not style or style:is_null() then
      gdebug.debugmsg(string.format("Item '%s' which claims to teach a martial art is missing martial_art", id:str()))
    elseif style:is_valid() then
      params.user:learn_style(style)
      return 1
    end
  end
  gdebug.debugmsg("ERROR: Invalid martial art")
  return 0
end

uses.MA_MANUAL = { use = ma_manual, on_tick = ma_manual }

---Whether the character gets air under water.
---@return boolean
function Character:breathes_under_water()
  for _, trait in ipairs(breathing_traits) do
    if self:has_trait(trait) then return true end
  end
  for _, gear in ipairs(breathing_gear) do
    if self:is_wearing(gear) then return true end
  end
  return false
end

---@class SexToyOptions
---@field moves integer How long it takes.

uses.sex_toy = {
  ---@param options table
  read = function(options)
    ---@type SexToyOptions
    return { moves = options.moves or 60000 }
  end,
  ---@param params ItemUseParams
  can_use = function(params)
    local user, item = params.user, params.item
    if user:is_npc() then return false end
    if user:is_mounted() then return false, locale.gettext("You can't do *that* while mounted") end
    if user:is_underwater() and not user:breathes_under_water() then
      return false, locale.gettext("Are you trying to drown yourself?")
    end
    if not item:units_sufficient(user) then
      return false, fill(locale.gettext("The %s's batteries are dead."), item:full_name())
    end
    return user:get_fatigue() < dead_tired, locale.gettext("*Your* batteries are dead.")
  end,
  ---@param params ItemUseParams
  use = function(params)
    local user, item = params.user, params.item
    ---@type SexToyOptions
    local options = params.options
    local start = item:ammo_remaining() > 0
        and locale.gettext("You fire up your %s and start getting the tension out.")
      or locale.gettext("You whip out your %s and start getting the tension out.")
    user:tell({ text = fill(start, item:full_name()) })
    user:assign_lua_activity({
      type = activity_vibe,
      moves = options.moves,
      name = "de-stressing",
      tools = { item },
    })
    return item:charges_per_use()
  end,
}

---@class TrainSkillOptions
---@field training_skill string
---@field training_skill_min_level integer
---@field training_skill_xp integer
---@field training_skill_xp_chance integer In percent, per interval.
---@field training_skill_max_level integer
---@field training_skill_fatigue integer Per interval.
---@field training_skill_interval integer In minutes.
---@field training_msg string

uses.train_skill = {
  ---@param options table
  read = function(options)
    ---@type TrainSkillOptions
    return {
      training_skill = (assert(options.training_skill, "needs `training_skill`")),
      training_skill_min_level = options.training_skill_min_level or 0,
      training_skill_xp = options.training_skill_xp or 0,
      training_skill_xp_chance = options.training_skill_xp_chance or 0,
      training_skill_max_level = options.training_skill_max_level or 0,
      training_skill_fatigue = options.training_skill_fatigue or 0,
      training_skill_interval = options.training_skill_interval or 0,
      training_msg = (assert(options.training_msg, "needs `training_msg`")),
    }
  end,
  ---@param params ItemUseParams
  use = function(params)
    local user, item = params.user, params.item
    ---@type TrainSkillOptions
    local options = params.options
    local skill = SkillId.new(options.training_skill)
    local name = skill:obj():name()
    if item:ammo_remaining() < item:ammo_required() then
      user:tell({ text = locale.gettext("This tool doesn't have enough charges.") })
      return 0
    end
    local level = user:get_skill_level(skill)
    if level < options.training_skill_min_level then
      local text = locale.gettext("Your skill isn't high enough yet to train using that (requires %s %s).")
      user:tell({ text = fill(text, options.training_skill_min_level, name) })
      return 0
    end
    if level >= options.training_skill_max_level then
      local text = locale.gettext("You can't train your %s beyond %s using that.")
      user:tell({ text = fill(text, name, options.training_skill_max_level) })
      return 0
    end

    local popup = PopupInputStr.new()
    popup:title(fill(locale.gettext("Train %s for how many hours?"), name))
    popup:width(3)
    local hours = popup:query_int()
    if hours <= 0 then return 0 end

    if options.training_msg ~= "" then user:tell({ text = locale.gettext(options.training_msg) }) end
    -- The activity reads these from the character, so that furniture can train too.
    user:set_value("training_iuse_skill", options.training_skill)
    user:set_value("training_iuse_skill_xp", tostring(options.training_skill_xp))
    user:set_value("training_iuse_skill_xp_max_level", tostring(options.training_skill_max_level))
    user:set_value("training_iuse_skill_fatigue", tostring(options.training_skill_fatigue))
    user:set_value("training_iuse_skill_interval", tostring(options.training_skill_interval))
    user:set_value("training_iuse_skill_xp_chance", tostring(options.training_skill_xp_chance))
    user:assign_lua_activity({
      type = activity_train,
      duration = TimeDuration.from_hours(hours),
      name = "training",
      str_values = { item:get_type():str() },
      -- The item that stands for a piece of furniture is nowhere, and the activity finds its power.
      tools = not item:has_flag(flag_pseudo) and { item } or nil,
    })
    return 0
  end,
}

---@class HandCrankOptions
---@field charge_interval TimeDuration
---@field charge_amount integer Charges that one interval of cranking gives.
---@field fatigue_per_interval integer
---@field ammo_type string
---@field activity_name string
---@field start_message string
---@field already_charged_message string
---@field need_battery_message string
---@field underwater_message string
---@field exhausted_message string
---@field fully_charged_message string

---The battery in the item, if cranking can charge it.
---@return Item?
function Item:crank_battery()
  local battery = self:current_magazine() ---@type Item?
  return battery and battery:has_flag(flag_recharge) and battery or nil
end

---Why the character cannot crank the item, or nil if they can.
---@param opts { item: Item, options: HandCrankOptions }
---@return string?
function Character:find_crank_obstacle(opts)
  if self:is_underwater() then return locale.gettext(opts.options.underwater_message) end
  if self:get_fatigue() >= dead_tired then return locale.gettext(opts.options.exhausted_message) end
  if not opts.item:crank_battery() then return locale.gettext(opts.options.need_battery_message) end
end

uses.HAND_CRANK = {
  ---@param options table
  read = function(options)
    local interval = options.charge_interval
    local duration ---@type TimeDuration
    if type(interval) == "number" then
      duration = TimeDuration.from_turns(math.floor(interval))
    else
      duration = TimeDuration.parse(interval or "144 seconds")
    end
    ---@type HandCrankOptions
    return {
      charge_interval = duration,
      charge_amount = options.charge_amount or 1,
      fatigue_per_interval = options.fatigue_per_interval or 1,
      ammo_type = options.ammo_type or "battery",
      activity_name = options.activity_name or "charging",
      start_message = options.start_message or "You start cranking the %s to charge its %s.",
      already_charged_message = options.already_charged_message
        or "You could use the %s to charge its %s, but it's already charged.",
      need_battery_message = options.need_battery_message or "You need a rechargeable battery cell to charge.",
      underwater_message = options.underwater_message or "It's not waterproof enough to work underwater.",
      exhausted_message = options.exhausted_message or "You're too exhausted to keep cranking.",
      fully_charged_message = options.fully_charged_message or "You've charged the battery completely.",
    }
  end,
  ---@param params ItemUseParams
  can_use = function(params)
    if params.user:is_npc() then return false end
    ---@type HandCrankOptions
    local options = params.options
    local obstacle = params.user:find_crank_obstacle({ item = params.item, options = options })
    return obstacle == nil, obstacle
  end,
  ---@param params ItemUseParams
  use = function(params)
    local user, item = params.user, params.item
    if user:is_npc() then return 0 end
    ---@type HandCrankOptions
    local options = params.options
    local obstacle = user:find_crank_obstacle({ item = item, options = options })
    if obstacle then
      user:tell({ kind = MsgType.info, text = obstacle })
      return 0
    end
    local battery = assert(item:crank_battery())
    local capacity = item:ammo_capacity(false)
    local remaining = item:ammo_remaining()
    if capacity <= remaining then
      local text = locale.gettext(options.already_charged_message)
      user:tell({ text = fill(text, item:full_name(), battery:full_name()) })
      return 0
    end
    user:tell({ text = fill(locale.gettext(options.start_message), item:full_name(), battery:full_name()) })
    local interval = options.charge_interval:to_turns()
    if interval <= 0 then interval = 144 end
    local amount = math.max(1, options.charge_amount)
    local intervals = (capacity - remaining + amount - 1) // amount
    user:assign_lua_activity({
      type = activity_hand_crank,
      moves = interval * intervals * moves_per_turn,
      name = options.activity_name,
      tools = { item },
      str_values = { options.ammo_type, options.fully_charged_message, options.exhausted_message },
    })
    user:get_activity().values = { interval, amount, options.fatigue_per_interval }
    return 0
  end,
}

---Whether a corpse can rise again as a slave.
---@return boolean
function Item:can_enzlave()
  if not self:is_corpse() then return false end
  local kind = self:get_mtype():obj()
  return kind:in_species(species_zombie)
    and kind:made_of(material_flesh)
    and kind:in_species(species_human)
    and self:is_active()
    and not self:has_var("zlave")
end

---How willing the character is to cut up a corpse: 0 does not care at all.
---@return integer
function Character:corpse_tolerance()
  if self:has_trait(trait_psychopath) or self:has_trait(trait_sapiovore) then return 0 end
  if self:has_trait_flag(flag_pred4) then return 5 end
  if self:has_trait_flag(flag_pred3) then return 7 end
  return 9
end

---The guilt of making a slave of someone's corpse.
---@param survival integer
function Character:regret_enzlaving(survival)
  local scale = 5 / math.max(1, survival)
  local bonus = math.floor(50 * scale)
  local worst = math.floor(250 * scale)
  if self:has_trait(trait_pacifist) then
    bonus, worst = bonus * 5, worst * 3
  elseif self:has_trait_flag(flag_pred1) then
    bonus = bonus // 4
  elseif self:has_trait_flag(flag_pred2) then
    bonus = bonus // 5
  end
  self:add_morale(
    morale_mutilate,
    -bonus,
    -worst,
    TimeDuration.from_turns(math.floor(1800 * scale)),
    TimeDuration.from_turns(math.floor(180 * scale)),
    false
  )
end

---@class EnzlaveOptions
---@field cost integer Charges that it takes, or what the item needs for one shot if negative.

uses.enzlave = {
  ---@param options table
  read = function(options)
    ---@type EnzlaveOptions
    return { cost = options.cost or -1 }
  end,
  ---@param params ItemUseParams
  can_use = function(params)
    local user = params.user
    --~ %s - name of the required skill.
    local needs = locale.gettext("You need at least %s 1.")
    if user:get_skill_level(skill_survival) < 1 then return false, fill(needs, skill_survival:obj():name()) end
    if user:is_mounted() then return false, locale.gettext("You cannot do that while mounted.") end
    return user:get_skill_level(skill_firstaid) >= 1, fill(needs, skill_firstaid:obj():name())
  end,
  ---@param params ItemUseParams
  use = function(params)
    local user, tool = params.user, params.item
    ---@type EnzlaveOptions
    local options = params.options
    if user:is_mounted() then
      user:tell({ kind = MsgType.info, text = locale.gettext("You cannot do that while mounted.") })
      return 0
    end
    local corpses = {} ---@type Item[]
    for _, item in ipairs(gapi.get_map():get_items_at(user:get_pos_ms()):items()) do
      if item:can_enzlave() then table.insert(corpses, item) end
    end
    if #corpses == 0 then
      user:tell({ text = locale.gettext("No suitable corpses") })
      return 0
    end

    local tolerance = user:corpse_tolerance()
    local survival = user:get_skill_level(skill_survival)
    if user:get_morale_level() <= 15 * (tolerance - survival) - 150 then
      gapi.add_msg(
        MsgType.neutral,
        locale.gettext(
          "The prospect of cutting up the corpse and letting it rise again as a slave is too much for you to deal with right now."
        )
      )
      return 0
    end

    local menu = UiList.new()
    menu:text(locale.gettext("Selectively butcher the downed zombie into a zombie slave?"))
    for i, corpse in ipairs(corpses) do
      menu:add(i, corpse:display_name(1))
    end
    local body = corpses[menu:query()]
    if not body then
      user:tell({ text = locale.gettext("Make love, not zlave.") })
      return 0
    end

    if tolerance > 5 then
      gapi.add_msg(MsgType.bad, locale.gettext("You feel horrible for mutilating and enslaving someone's corpse."))
      user:regret_enzlaving(survival)
    elseif tolerance > 0 then
      gapi.add_msg(MsgType.neutral, locale.gettext("Well, it's more constructive than just chopping 'em into gooey meat…"))
    end

    -- Roughly 10 to 40 for a zombie, with up to 25 more for damage to the corpse.
    local kind = body:get_mtype():obj()
    local difficulty = body:get_damage_level(4) * 5 + kind.hp // 10 + kind.speed // 5
    local firstaid = user:get_skill_level(skill_firstaid)
    local skills = (survival + firstaid + user.dex_cur // 2) * 2
    local success = gapi.rng(0, skills) - gapi.rng(0, difficulty)
    local moves = difficulty * 12 * moves_per_turn // math.max(1, firstaid)

    user:assign_lua_activity({ type = activity_make_zlave, moves = moves, str_values = { body:display_name(1) } })
    user:get_activity().values = { success }
    return options.cost >= 0 and options.cost or tool:ammo_required()
  end,
}

---@class AmmoBeltOptions
---@field belt string The empty belt that the linkage makes.

uses.ammobelt = {
  ---@param options table
  read = function(options)
    ---@type AmmoBeltOptions
    return { belt = (assert(options.belt, "needs `belt`")) }
  end,
  ---@param params ItemUseParams
  use = function(params)
    local user = params.user
    ---@type AmmoBeltOptions
    local options = params.options
    local belt = gapi.create_item(ItypeId.new(options.belt), -1)
    belt:ammo_unset()
    if not user:can_reload(belt) then
      local text = locale.gettext("Insufficient ammunition to assemble %s")
      user:tell({ text = fill(text, belt:tname(1, true, 0)) })
      return 0
    end
    user:reload_new_item({ item = belt, prompt = true })
    return 0
  end,
  ---@param params ItemInfoParams
  info = function(params)
    ---@type AmmoBeltOptions
    local options = params.options
    local text = fill(locale.gettext("Can be used to assemble: %s"), ItypeId.new(options.belt):obj():get_name(1))
    return { { category = "AMMO", text = text } }
  end,
}

return uses
