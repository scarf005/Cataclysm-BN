-- Item uses that start work on a tile, by the id that items name in `use_action`.

require("lua/lib/methods")
local helpers = require("lua/iuse/helpers")
local one_in = helpers.one_in
local dice, fill = helpers.dice, helpers.fill

local activity_burrow = ActivityTypeId.new("ACT_BURROW")
local activity_chop_logs = ActivityTypeId.new("ACT_CHOP_LOGS")
local activity_chop_planks = ActivityTypeId.new("ACT_CHOP_PLANKS")
local activity_chop_tree = ActivityTypeId.new("ACT_CHOP_TREE")
local activity_churn = ActivityTypeId.new("ACT_CHURN")
local activity_clear_rubble = ActivityTypeId.new("ACT_CLEAR_RUBBLE")
local activity_dig = ActivityTypeId.new("ACT_DIG")
local activity_dig_channel = ActivityTypeId.new("ACT_DIG_CHANNEL")
local activity_fill_pit = ActivityTypeId.new("ACT_FILL_PIT")
local activity_fish = ActivityTypeId.new("ACT_FISH")
local activity_jackhammer = ActivityTypeId.new("ACT_JACKHAMMER")
local activity_pickaxe = ActivityTypeId.new("ACT_PICKAXE")
local activity_pry_nails = ActivityTypeId.new("ACT_PRY_NAILS")
local item_log = ItypeId.new("log")
local morale_gravedigger = MoraleTypeDataId.new("morale_gravedigger")
local skill_mechanics = SkillId.new("mechanics")
local terrain_channel = TerId.new("t_water_moving_sh")
local terrain_grave = TerId.new("t_grave")
local terrain_grave_new = TerId.new("t_grave_new")
local terrain_stump = TerId.new("t_stump")
local terrain_trunk = TerId.new("t_trunk")
local trait_eatdead = MutationBranchId.new("EATDEAD")
local trait_psychopath = MutationBranchId.new("PSYCHOPATH")
local trait_saprovore = MutationBranchId.new("SAPROVORE")
local trait_spiritual = MutationBranchId.new("SPIRITUAL")

local moves_per_second = 100
local moves_per_minute = 60 * moves_per_second
-- The strength above which work on rock gets no faster.
local max_mining_strength = 24

---@param pos TripointBubMs
---@return TerRaw
local ter_at = function(pos) return gapi.get_map():get_ter_at(pos):obj() end

---@param pos TripointBubMs
---@return boolean
local is_at_avatar = function(pos) return pos == gapi.get_avatar():get_pos_ms() end

---Moves of work left for the user when up to three others help. Names the others.
---@param moves integer
---@return integer
function Character:share_work(moves)
  local others = self:get_crafting_helpers(3)
  for _, other in ipairs(others) do
    gapi.add_msg(MsgType.info, fill(locale.gettext("%s helps with this task…"), other.name))
  end
  return moves * (10 - #others) // 10
end

local uses = {}

---Furniture hides the terrain even when only the terrain could be cut.
---@param pos TripointBubMs
---@param kind string
---@return { duration: TimeDuration }?
local cut_data = function(pos, kind)
  local furn = gapi.get_map():get_furn_at(pos):obj()
  if not furn:str_id():is_null() then return furn:get_cut_data(kind) end
  return ter_at(pos):get_cut_data(kind)
end

---@param params ItemUseParams
---@param opts { kind: string, type: ActivityTypeId, self_messages: string[] }
local cut = function(params, opts)
  local user, tool = params.user, params.item
  local torch = opts.kind == "oxytorch"
  if (torch and user:is_npc()) or user:is_kept_by_riding() then return 0 end
  if torch and not user:has_quality(QualityId.new("GLARE"), 2) then
    user:tell({ kind = MsgType.info, text = locale.gettext("You need welding goggles to do that.") })
    return 0
  end
  ---@param pos TripointBubMs
  local can_cut = function(pos) return pos ~= user:get_pos_ms() and cut_data(pos, opts.kind) ~= nil end
  local pos = gapi.choose_adjacent_highlight(
    locale.gettext("Cut up metal where?"),
    locale.gettext("There is no metal to cut up nearby."),
    can_cut
  )
  if not pos then return 0 end
  if pos == user:get_pos_ms() then
    for _, text in ipairs(opts.self_messages) do
      user:tell({ kind = MsgType.info, text = text })
    end
    return 0
  end
  local data = cut_data(pos, opts.kind)
  if not data then
    user:tell({ kind = MsgType.info, text = locale.gettext("You can't cut that.") })
    return 0
  end
  if torch then
    local fuel = tool:ammo_required() * data.duration:to_seconds()
    if fuel > tool:ammo_remaining() then
      local text = locale.gettext("Your %1$s doesn't have enough charges to cut this, %2$s required.")
      user:tell({ kind = MsgType.bad, text = fill(text, tool:full_name(), fuel) })
      return 0
    end
  end
  gapi.start_cut(user, { type = opts.type, kind = opts.kind, pos = pos, tool = tool })
  return 0
end

---@param params ItemUseParams
uses.HACKSAW = function(params)
  return cut(params, {
    kind = "hacksaw",
    type = ActivityTypeId.new("ACT_HACKSAW"),
    self_messages = { locale.gettext("Why would you do that?"), locale.gettext("You're not even chained to a boiler.") },
  })
end

---@param params ItemUseParams
local boltcutters = function(params)
  return cut(params, {
    kind = "boltcut",
    type = ActivityTypeId.new("ACT_BOLTCUTTING"),
    self_messages = { locale.gettext("You neatly sever all of the veins and arteries in your body.  Oh wait, Never mind.") },
  })
end

---@param params ItemUseParams
local oxytorch = function(params)
  return cut(params, {
    kind = "oxytorch",
    type = ActivityTypeId.new("ACT_OXYTORCH"),
    self_messages = { locale.gettext("Yuck.  Acetylene gas smells weird.") },
  })
end

---@param params ItemUseParams
local pick_lock = function(params)
  local user, tool, pos = params.user, params.item, params.pos
  if user:is_npc() then return 0 end
  if pos == user:get_pos_ms() then
    local target = gapi.select_lock()
    if not target then return 0 end
    pos = target
  end
  if not gapi.has_pickable_lock(pos) then return 0 end
  local seconds = 5
  if not tool:has_flag(JsonFlagId.new("PERFECT_LOCKPICK")) then
    local skill = user.dex_cur + user:get_skill_level(skill_mechanics)
    seconds = math.max(10, (10 - tool:get_quality("LOCKPICK")) * 60 - skill * 23)
  end
  gapi.start_lockpick(user, { pos = pos, duration = TimeDuration.from_seconds(seconds), tool = tool })
  return tool:charges_per_use()
end

-- These actions also run when an active item ticks. The hacksaw only runs on use.
uses.BOLTCUTTERS = { use = boltcutters, on_tick = boltcutters }
uses.OXYTORCH = { use = oxytorch, on_tick = oxytorch }
uses.PICK_LOCK = { use = pick_lock, on_tick = pick_lock }

---@param pos TripointBubMs
---@return boolean
local has_nails = function(pos) return not is_at_avatar(pos) and not ter_at(pos).nail_pull_result:is_null() end

---Pulls nails, for example out of boards.
---@param params ItemUseParams
uses.HAMMER = function(params)
  local user = params.user
  if user:is_kept_by_riding() then return 0 end
  local pos = gapi.choose_adjacent_highlight(
    locale.gettext("Pry where?"),
    locale.gettext("There is nothing to pry nearby."),
    has_nails
  )
  if not pos then return 0 end
  if not has_nails(pos) then
    if pos == user:get_pos_ms() then
      user:tell({ text = locale.gettext("You try to hit yourself with the hammer.") })
      user:tell({ text = locale.gettext("But you can't touch this.") })
    else
      user:tell({ kind = MsgType.info, text = locale.gettext("You can't pry that.") })
    end
    return 0
  end
  user:assign_lua_activity({ type = activity_pry_nails, moves = 30 * moves_per_second, pos = pos })
  return params.item:charges_per_use()
end

---@class PryResult
---@field result FurnId|TerId what is left
---@field items string item group
---@field volume string
---@field sound string
---@field message string

---@class PryData
---@field quality integer
---@field difficulty integer
---@field bonus_mult integer
---@field alarm boolean
---@field breakable boolean
---@field fail_message string
---@field opened PryResult
---@field broken PryResult

---@class Pryable
---@field data PryData
---@field set fun(id: FurnId|TerId)

---What prying does at this tile. Furniture hides the terrain below it.
---@param pos TripointBubMs
---@return Pryable?
local get_pryable = function(pos)
  local map = gapi.get_map()
  local furniture = map:get_furn_at(pos):obj():get_pry_data()
  if furniture then
    return { data = furniture, set = function(id) map:set_furn_at(pos, id:int_id()) end }
  end
  local terrain = ter_at(pos):get_pry_data()
  return terrain and { data = terrain, set = function(id) map:set_ter_at(pos, id:int_id()) end }
end

---Sounds an alarm and sends the police in half an hour, unless they are on their way.
function Character:raise_alarm()
  gapi.send_event("triggers_alarm", { character = self })
  gapi.sound({
    pos = self:get_pos_ms(),
    volume = "100 dB",
    category = "alarm",
    text = locale.gettext("an alarm sound!"),
    id = "environment",
    variant = "alarm",
  })
  gapi.add_timed_event({
    type = "wanted",
    delay = TimeDuration.from_minutes(30),
    pos = self:abs_pos():to_sm(),
    once = true,
  })
end

---@param pos TripointBubMs
function Character:refuse_to_pry(pos)
  local ter = ter_at(pos)
  if pos == self:get_pos_ms() then
    self:tell({ kind = MsgType.info, text = locale.gettext("You attempt to pry open your wallet but alas.  You are just too miserly.") })
  elseif not ter:has_flag("LOCKED") and not ter.open:is_null() then
    self:tell({ kind = MsgType.info, text = locale.gettext("You notice the door is unlocked, so you simply open it.") })
    gapi.get_map():set_ter_at(pos, ter.open:int_id())
  else
    self:tell({ kind = MsgType.info, text = locale.gettext("You can't pry that.") })
  end
end

---Opens or breaks what the user pries at.
---@param opts { pos: TripointBubMs, pryable: Pryable, level: integer } `level` is that of the tool
function Character:pry(opts)
  local pos, pryable, level = opts.pos, opts.pryable, opts.level
  local data = pryable.data
  local strength = self.str_cur
  -- A better tool than needed makes it easier, and strength makes it faster.
  local difficulty = data.difficulty - (level - data.quality) * data.bonus_mult
  self:mod_moves(-math.max(20, difficulty * 50 - strength * 10))

  local opened, broken = data.opened, data.broken
  if dice({ count = 4, sides = difficulty }) < dice({ count = 4, sides = strength }) then
    self:tell({ kind = MsgType.good, text = opened.message })
    pryable.set(opened.result)
    if opened.volume ~= "0 dB" then
      gapi.sound({
        pos = pos,
        volume = opened.volume,
        category = "combat",
        text = opened.sound,
        id = "tool",
        variant = "crowbar",
      })
    end
    gapi.get_map():create_item_group_at(pos, opened.items)
    if data.alarm then self:raise_alarm() end
    return
  end

  -- Skill, strength and a good tool keep it whole.
  if
    data.breakable
    and dice({ count = 4, sides = difficulty }) > (dice({ count = 2, sides = self:get_skill_level(skill_mechanics) }) + dice({ count = 2, sides = strength })) * level
  then
    self:tell({ kind = MsgType.mixed, text = broken.message })
    gapi.sound({
      pos = pos,
      volume = broken.volume,
      category = "combat",
      text = broken.sound,
      id = "smash",
      variant = "door",
    })
    pryable.set(broken.result)
    gapi.get_map():create_item_group_at(pos, broken.items)
    if data.alarm then self:raise_alarm() end
    return
  end
  self:tell({ text = data.fail_message })
end

---@param params ItemUseParams
uses.CROWBAR = function(params)
  local user = params.user
  if user:is_kept_by_riding() then return 0 end
  local can_pry = function(pos) return pos ~= user:get_pos_ms() and get_pryable(pos) ~= nil end
  local pos = params.pos
  if pos == user:get_pos_ms() then
    local chosen = gapi.choose_adjacent_highlight(
      locale.gettext("Pry where?"),
      locale.gettext("There is nothing to pry nearby."),
      can_pry
    )
    if not chosen then return 0 end
    pos = chosen
  end
  -- A claw hammer opens crates, but only a crowbar opens doors. The tool in use counts, not a better one carried.
  local pryable = pos ~= user:get_pos_ms() and get_pryable(pos) or nil
  if not pryable then
    user:refuse_to_pry(pos)
    return 0
  end

  local level = params.item:get_quality("PRY")
  if level < pryable.data.quality then
    user:tell({ text = fill(locale.gettext("You can't get sufficient leverage to open that with your %s."), params.item:full_name()) })
    user:mod_moves(10)
    return 0
  end
  user:pry({ pos = pos, pryable = pryable, level = level })
  return params.item:charges_per_use()
end

---@param params ItemUseParams
uses.MAKEMOUND = function(params)
  local user = params.user
  if user:is_kept_by_riding() then return 0 end
  local pos = gapi.choose_adjacent(locale.gettext("Till soil where?"))
  if not pos then return 0 end
  if pos == user:get_pos_ms() then
    user:tell({ kind = MsgType.info, text = locale.gettext("You think about jumping on a shovel, but then change up your mind.") })
    return 0
  end
  local map = gapi.get_map()
  if not map:has_flag_at("PLOWABLE", pos) or map:has_flag_at("PLANT", pos) then
    user:tell({ text = locale.gettext("You can't churn up this ground.") })
    return 0
  end
  user:tell({ text = locale.gettext("You start churning up the earth here.") })
  user:assign_lua_activity({
    type = activity_churn,
    moves = 180 * moves_per_second,
    pos = pos,
    item_position = user:get_item_position(params.item),
  })
  return params.item:charges_per_use()
end

---Whether nothing but items lies on ground that can be dug.
---@param pos TripointBubMs
---@return boolean
local is_clear_ground = function(pos)
  local map = gapi.get_map()
  return ter_at(pos):get_dig_data() ~= nil
    and map:get_furn_at(pos):str_id():is_null()
    and map:get_trap_at(pos):str_id():is_null()
    and not map:get_vehicle_at(pos)
end

---@param pos TripointBubMs
---@return boolean
local has_items = function(pos) return #gapi.get_map():get_items_at(pos):items() > 0 end

---Lets the player choose where the excavated earth goes.
---@return TripointBubMs?
function Character:choose_deposit()
  local is_open = function(pos) return gapi.get_map():is_passable(pos) end
  local pos = gapi.choose_adjacent_highlight(
    locale.gettext("Deposit excavated materials where?"),
    locale.gettext("There is nowhere to deposit the excavated materials."),
    is_open
  )
  if pos and not is_open(pos) then
    self:tell({ text = locale.gettext("You can't deposit the excavated materials onto an impassable location.") })
    return nil
  end
  return pos
end

---@param opts { params: ItemUseParams, type: ActivityTypeId, name: string, deposit: TripointBubMs, digging: { result: TerId, items: string, time: TimeDuration } }
---@return integer
local start_digging = function(opts)
  local params = opts.params
  local user = params.user
  local pos = user:get_pos_ms()
  -- The times are for a strength of 10. A better tool saves time.
  local seconds = math.floor(opts.digging.time:to_minutes() * (10.0 / math.max(1, user.str_cur)) * 60)
  seconds = math.max(10 * 60, seconds // params.item:get_quality("DIG"))
  user:assign_lua_activity({
    type = opts.type,
    moves = user:share_work(seconds * moves_per_second),
    name = opts.name,
    coords = { pos, opts.deposit },
    str_values = { opts.digging.result:str(), opts.digging.items },
  })
  return params.item:charges_per_use()
end

---What the avatar feels about digging up a grave.
function Character:disturb_grave()
  local you = gapi.get_avatar()
  ---@param opts { bonus: integer, max: integer, hours: integer, decay_hours: integer }
  local feel = function(opts)
    you:add_morale(
      morale_gravedigger,
      opts.bonus,
      opts.max,
      TimeDuration.from_hours(opts.hours),
      TimeDuration.from_hours(opts.decay_hours),
      false,
      nil
    )
  end
  if
    you:has_trait(trait_spiritual)
    and not you:has_trait(trait_psychopath)
    and gapi.query_yn(locale.gettext("Would you really touch the sacred resting place of the dead?"))
  then
    gapi.add_msg(MsgType.info, locale.gettext("Exhuming a grave is really against your beliefs."))
    feel({ bonus = -50, max = -100, hours = 48, decay_hours = 12 })
    if one_in(3) then you:vomit() end
  elseif you:has_trait(trait_psychopath) then
    self:tell({ kind = MsgType.good, text = locale.gettext("Exhuming a grave is fun now, where there is no one to object.") })
    feel({ bonus = 25, max = 50, hours = 2, decay_hours = 1 })
  elseif not you:has_trait(trait_eatdead) and not you:has_trait(trait_saprovore) then
    self:tell({ kind = MsgType.bad, text = locale.gettext("Exhuming this grave is utterly disgusting!") })
    feel({ bonus = -25, max = -50, hours = 2, decay_hours = 1 })
    if one_in(5) then self:vomit() end
  end
end

---@param params ItemUseParams
uses.DIG = function(params)
  local user = params.user
  if user:is_kept_by_riding() then return 0 end
  local pos = user:get_pos_ms()
  local ground = ter_at(pos)
  local digging = ground:get_dig_data()
  if not digging or not is_clear_ground(pos) or (has_items(pos) and ground:str_id() ~= terrain_grave_new) then
    user:tell({ text = locale.gettext(
        "You can't dig a pit in this location.  Ensure it is clear diggable ground with no items or obstacles."
      ) })
    return 0
  end
  local is_grave = ground:str_id() == terrain_grave
  -- This counts every tool at hand, unlike the time.
  if user:crafting_inventory():max_quality("DIG") < digging.quality then
    user:tell({ text = is_grave and locale.gettext("You can't exhume a grave without a better digging tool.")
        or locale.gettext("You don't have a good enough digging tool to dig there!") })
    return 0
  end
  local deposit = user:choose_deposit()
  if not deposit then return 0 end
  if is_grave then user:disturb_grave() end
  return start_digging({
    params = params,
    type = activity_dig,
    name = is_grave and "grave" or ground:name(),
    deposit = deposit,
    digging = digging,
  })
end

---Leads flowing water into the tile of the user.
---@param params ItemUseParams
uses.DIG_CHANNEL = function(params)
  local user = params.user
  if user:is_kept_by_riding() then return 0 end
  local pos = user:get_pos_ms()
  ---@param step { x: integer, y: integer }
  local is_flowing = function(step)
    return gapi.get_map():has_flag_at("CURRENT", pos + TripointRelMs.new(step.x, step.y, 0))
  end
  local digging = ter_at(pos):get_dig_data()
  if
    not digging
    or not is_clear_ground(pos)
    or has_items(pos)
    or not (is_flowing({ x = 0, y = -1 }) or is_flowing({ x = 0, y = 1 }) or is_flowing({ x = 1, y = 0 }) or is_flowing({ x = -1, y = 0 }))
  then
    user:tell({ text = locale.gettext(
        "You can't dig a channel in this location.  Ensure it is clear diggable ground with no items or obstacles, adjacent to flowing water."
      ) })
    return 0
  end
  local deposit = user:choose_deposit()
  if not deposit then return 0 end
  return start_digging({
    params = params,
    type = activity_dig_channel,
    name = ter_at(pos):name(),
    deposit = deposit,
    digging = { result = terrain_channel, items = digging.items, time = TimeDuration.from_minutes(60) },
  })
end

---@param pos TripointBubMs
---@return boolean
local can_fill = function(pos) return not is_at_avatar(pos) and not ter_at(pos).fill_result:is_null() end

---@param params ItemUseParams
uses.FILL_PIT = function(params)
  local user = params.user
  if user:is_kept_by_riding() then return 0 end
  local pos = gapi.choose_adjacent_highlight(
    locale.gettext("Fill which pit or mound?"),
    locale.gettext("There is no pit or mound to fill nearby."),
    can_fill
  )
  if not pos then return 0 end
  if not can_fill(pos) then
    user:tell({ kind = MsgType.info, text = pos == user:get_pos_ms() and locale.gettext("You decide not to bury yourself that early.")
        or locale.gettext("There is nothing to fill.") })
    return 0
  end
  user:assign_lua_activity({
    type = activity_fill_pit,
    moves = user:share_work(ter_at(pos).fill_minutes * moves_per_minute),
    pos = pos,
    item_position = user:get_item_position(params.item),
  })
  return params.item:charges_per_use()
end

---@param params ItemUseParams
uses.CLEAR_RUBBLE = function(params)
  local user = params.user
  if user:is_kept_by_riding() then return 0 end
  local is_rubble = function(pos) return gapi.get_map():has_flag_at("RUBBLE", pos) end
  local pos = gapi.choose_adjacent_highlight(
    locale.gettext("Clear rubble where?"),
    locale.gettext("There is no rubble to clear nearby."),
    is_rubble
  )
  if not pos then return 0 end
  if not is_rubble(pos) then
    user:tell({ kind = MsgType.bad, text = locale.gettext("There's no rubble to clear.") })
    return 0
  end
  local speed = math.max(params.item:get_quality("DIG") - 1, 1)
  user:assign_lua_activity({
    type = activity_clear_rubble,
    moves = user:share_work(30 * moves_per_second) // speed,
    index = speed,
    pos = pos,
  })
  return params.item:charges_per_use()
end

---Starts to break rock or pavement. Returns whether it did.
---@param opts { params: ItemUseParams, type: ActivityTypeId, question: string, refusal: string, text: string, time: TimeDuration, seconds_per_strength: integer, keeps_tool: boolean }
---@return boolean
local start_mining = function(opts)
  local params = opts.params
  local user = params.user
  if user:is_kept_by_riding() or user:is_kept_by_diving() then return false end
  local pos = params.pos
  if pos == user:get_pos_ms() then
    local chosen = gapi.choose_adjacent(opts.question)
    if not chosen then return false end
    pos = chosen
  end
  local map = gapi.get_map()
  if not map:has_flag_at("MINEABLE", pos) then
    user:tell({ kind = MsgType.info, text = opts.refusal })
    return false
  end
  if map:get_vehicle_at(pos) then
    user:tell({ text = locale.gettext("There's a vehicle in the way!") })
    return false
  end
  local missing_strength = max_mining_strength - math.min(user.str_cur, max_mining_strength)
  local moves = opts.time:to_minutes() * moves_per_minute + missing_strength * opts.seconds_per_strength * moves_per_second
  -- Flat ground like pavement breaks up much more easily.
  if map:move_cost(pos) == 2 then moves = moves // 2 end
  user:assign_lua_activity({
    type = opts.type,
    moves = user:share_work(moves),
    pos = pos,
    tools = opts.keeps_tool and { params.item } or nil,
  })
  user:tell({ text = fill(opts.text, ter_at(pos):name(), params.item:full_name()) })
  return true
end

---@param params ItemUseParams
uses.JACKHAMMER = function(params)
  if not params.user:has_enough_charges(params.item) then return 0 end
  local started = start_mining({
    params = params,
    type = activity_jackhammer,
    question = locale.gettext("Drill where?"),
    refusal = locale.gettext("You can't drill there."),
    text = locale.gettext("You start drilling into the %1$s with your %2$s."),
    time = TimeDuration.from_minutes(10),
    seconds_per_strength = 75,
    keeps_tool = true,
  })
  return started and params.item:charges_per_use() or 0
end

---@param params ItemUseParams
uses.PICKAXE = function(params)
  if params.user:is_npc() then return 0 end
  start_mining({
    params = params,
    type = activity_pickaxe,
    question = locale.gettext("Mine where?"),
    refusal = locale.gettext("You can't mine there."),
    text = locale.gettext("You strike the %1$s with your %2$s."),
    time = TimeDuration.from_minutes(30),
    seconds_per_strength = 225,
    keeps_tool = true,
  })
  -- The end of the work takes the charges.
  return 0
end

---Digs with the teeth of a rat mutant.
---@param params ItemUseParams
uses.BURROW = function(params)
  if params.user:is_npc() then return 0 end
  start_mining({
    params = params,
    type = activity_burrow,
    question = locale.gettext("Burrow where?"),
    refusal = locale.gettext("You can't burrow there."),
    text = locale.gettext("You start tearing into the %1$s with your %2$s."),
    time = TimeDuration.from_minutes(20),
    seconds_per_strength = 150,
    keeps_tool = false,
  })
  return 0
end

---@return boolean
function Item:is_log() return self:get_type() == item_log end

---Takes away a log that the user stands on or, failing that, that the player chooses.
---@return boolean
function Character:take_log()
  local pos = self:get_pos_ms()
  for _, item in ipairs(gapi.get_map():get_items_at(pos):items()) do
    if item:is_log() then
      item:detach()
      return true
    end
  end
  local log = self:is_avatar() and gapi.choose_item({ title = locale.gettext("Cut up what?"), filter = Item.is_log })
  if log then log:detach() end
  return log ~= nil and log ~= false
end

---@param params ItemUseParams
uses.LUMBER = function(params)
  local user = params.user
  if user:is_kept_by_riding() then return 0 end
  if not user:take_log() then
    user:tell({ kind = MsgType.info, text = locale.gettext("You do not have that item!") })
    return 0
  end
  user:tell({ text = locale.gettext("You cut the log into planks.") })
  user:assign_lua_activity({ type = activity_chop_planks, moves = 20 * moves_per_minute, pos = user:get_pos_ms() })
  return params.item:charges_per_use()
end

---@param opts { params: ItemUseParams, type: ActivityTypeId, pos: TripointBubMs }
---@return integer
local start_chopping = function(opts)
  local params = opts.params
  local user = params.user
  user:assign_lua_activity({
    type = opts.type,
    moves = user:share_work(user:chop_moves(params.item)),
    pos = opts.pos,
    item_position = user:get_item_position(params.item),
    tools = { params.item },
  })
  return params.item:charges_per_use()
end

---@param pos TripointBubMs
---@return boolean
local is_tree = function(pos) return not is_at_avatar(pos) and gapi.get_map():has_flag_at("TREE", pos) end

---@param params ItemUseParams
uses.CHOP_TREE = function(params)
  local user = params.user
  if user:is_kept_by_riding() then return 0 end
  local pos = gapi.choose_adjacent_highlight(
    locale.gettext("Chop down which tree?"),
    locale.gettext("There is no tree to chop down nearby."),
    is_tree
  )
  if not pos then return 0 end
  if not is_tree(pos) then
    user:tell({ kind = MsgType.info, text = pos == user:get_pos_ms() and locale.gettext("You're not stern enough to shave yourself with THIS.")
        or locale.gettext("You can't chop down that.") })
    return 0
  end
  return start_chopping({ params = params, type = activity_chop_tree, pos = pos })
end

---@param pos TripointBubMs
---@return boolean
local is_trunk = function(pos)
  local id = ter_at(pos):str_id()
  return id == terrain_trunk or id == terrain_stump
end

---@param params ItemUseParams
uses.CHOP_LOGS = function(params)
  local user = params.user
  if user:is_kept_by_riding() then return 0 end
  local pos = gapi.choose_adjacent_highlight(
    locale.gettext("Chop which tree trunk?"),
    locale.gettext("There is no tree trunk to chop nearby."),
    is_trunk
  )
  if not pos then return 0 end
  if not is_trunk(pos) then
    user:tell({ kind = MsgType.info, text = locale.gettext("You can't chop that.") })
    return 0
  end
  return start_chopping({ params = params, type = activity_chop_logs, pos = pos })
end

---What the user thinks of a fishing spot, by its rank from 1 to 5.
---@param rank integer
---@return string
local describe_spot = function(rank)
  if rank == 1 then return locale.gettext("You doubt you will catch too much here, but surely theres some") end
  if rank == 2 then return locale.gettext("You think there might be a few things to catch here") end
  if rank == 3 then return locale.gettext("You see at least one catch, should be a decent spot") end
  if rank == 4 then return locale.gettext("You see several catches already, this should be a great spot") end
  return locale.gettext("You see a massive number of catches here, this is as good as it gets")
end

---@param params ItemUseParams
uses.FISH_ROD = function(params)
  local user = params.user
  if user:is_npc() or user:is_kept_by_riding() then return 0 end
  local map = gapi.get_map()
  for _, pos in ipairs(map:points_in_radius(user:get_pos_ms(), 1)) do
    local rank = map:has_flag_at("FISHABLE", pos) and gapi.good_fishing_spot(pos) or 0
    if rank > 0 then
      user:tell({ kind = MsgType.info, text = describe_spot(rank) })
      user:tell({ text = locale.gettext("You cast your line and wait to hook something…") })
      user:assign_lua_activity({
        type = activity_fish,
        duration = TimeDuration.from_hours(5),
        name = params.item:full_name(),
        pos = pos,
        tools = { params.item },
      })
      return 0
    end
  end
  user:tell({ kind = MsgType.info, text = locale.gettext("You can't fish there!") })
  return 0
end

return uses
