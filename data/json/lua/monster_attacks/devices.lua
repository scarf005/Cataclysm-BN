-- Special attacks of machines: bombs that fly, their carriers and searchlights.

require("lua/monster_attacks/methods")
local common = require("lua/monster_attacks/common")
local one_in, whole = common.one_in, common.whole

local effect_countdown = EffectTypeId.new("countdown")
local item_searchlight_settings = ItypeId.new("processor")
local mon_searchlight = MonsterTypeId.new("mon_turret_searchlight")
local ter_generator = TerId.new("t_plut_generator")

local attacks = {}
---@type table<string, MonsterAttackWhen>
local when = {}

---Turns off a special attack that can never work, and tells developers why.
---@param opts { attack: string, why: string }
function Monster:retire_attack(opts)
  gapi.add_msg(MsgType.debug, opts.why .. " in " .. opts.attack .. " special for " .. self:name(1) .. ".")
  self:set_special_attack_enabled(opts.attack, false)
end

---The lit bomb that the monster carries.
---@return { type: ItypeId, charges: integer, radius: integer }?
function Monster:get_bomb()
  local ammo = self:get_ammo_types()[1]
  local lit = ammo and ammo:obj():get_transform()
  local radius = lit and lit.target:obj():get_blast_radius()
  if not lit or not radius then return nil end
  return { type = lit.target, charges = lit.charges, radius = radius }
end

-- HACK: The effect stands for the timer of the bomb.  A monster should carry the lit bomb instead, once the game
-- processes what monsters carry.
when.KAMIKAZE = { { with_effect = "countdown" }, { has_target = true } }
---@param params MonsterAttackParams
function attacks.KAMIKAZE(params)
  local monster = params.monster
  local bomb = monster:get_bomb()
  if not bomb then
    monster:retire_attack({ attack = "KAMIKAZE", why = "Missing or invalid bomb" })
    return true
  end
  if monster:has_effect(effect_countdown) then
    if monster:get_effect_dur(effect_countdown) == TimeDuration.from_turns(1) then
      local pos = monster:get_pos_ms()
      monster:die(nil)
      gapi.get_map():set_off_bomb({ pos = pos, item = bomb.type })
    end
    return false
  end

  local target = monster:attack_target()
  if not target then return false end
  -- Range is (radius + distance they expect to gain on you during the countdown)
  -- We double target speed because if the player is walking and then start to run their effective speed doubles
  -- .65 factor was determined experimentally to be about the factor required for players to be able to *just barely*
  -- outrun the explosion if they drop everything and run.
  local gain = monster:get_speed() / (target:get_speed() * 2) * bomb.charges
  local range = math.max(1, whole(0.65 * (bomb.radius + 1 + gain)))
  if not monster:has_in_reach({ target = target, range = range }) then return false end
  monster:add_effect(effect_countdown, TimeDuration.from_turns(bomb.charges + 1))
  monster:show({ text = locale.gettext("The %s lights up menacingly."), type = MsgType.bad })
  return true
end

---@class CarriedHack
---@field text string? shown when it deploys, with a place for the name of the carrier
---@field weight integer how often it is picked
---@field ammo_share number deploys only when no more than this share of all ammo is left

---Which hack the monster deploys next, or nil if none is ready.
---@param opts { hacks: table<string, CarriedHack>, ammo_share: number }
---@return { type: ItypeId, text: string? }?
function Monster:pick_hack(opts)
  local ready, total = {}, 0
  for _, type in ipairs(self:get_ammo_types()) do
    local hack = opts.hacks[type:str()] or { weight = 200, ammo_share = 1 }
    if (self:get_ammo(type) or 0) > 0 and hack.ammo_share >= opts.ammo_share then
      total = total + hack.weight
      table.insert(ready, { type = type, text = hack.text, up_to = total })
    end
  end
  if total == 0 then return nil end
  local roll = gapi.rng(1, total)
  for _, hack in ipairs(ready) do
    if roll <= hack.up_to then return hack end
  end
  return nil
end

---Sends out a hack against the avatar, if it is in range and there is room.
---@param opts { attack: string, hacks: table<string, CarriedHack> }
function Monster:deploy_hack(opts)
  if not self:can_act() or not self:has_in_reach({ target = gapi.get_avatar(), range = 30 }) then return end
  local free = gapi.get_map():find_tiles({ pos = self:get_pos_ms(), radius = 1, empty = true })
  if #free == 0 then return end

  local full, left = 0, 0
  for _, count in pairs(self:get_type():obj():starting_ammo()) do
    full = full + count
  end
  for _, type in ipairs(self:get_ammo_types()) do
    left = left + (self:get_ammo(type) or 0)
  end
  if full == 0 or left == 0 then
    -- We've run out of ammo, get angry and toggle the special off.
    if full > 0 then self.anger = 100 end
    self:retire_attack({ attack = opts.attack, why = "No ammo" })
    return
  end
  local hack = self:pick_hack({ hacks = opts.hacks, ammo_share = left / full })
  if not hack then return end

  self:mod_moves(-60)
  self:set_ammo(hack.type, (self:get_ammo(hack.type) or 0) - 1)
  if hack.text then self:show({ text = hack.text, type = MsgType.bad }) end
  local placed = hack.type:obj():get_placed_monster()
  if not placed then
    self:retire_attack({ attack = opts.attack, why = "Invalid bomb" })
    return
  end
  self:raise_ally({ id = placed, pos = (assert(free[gapi.rng(1, #free)])) })
end

---@param params MonsterAttackParams
function attacks.GRENADIER(params)
  local monster = params.monster
  if monster:attitude_to(gapi.get_avatar()) == Attitude.Friendly then return false end
  monster:deploy_hack({
    attack = "GRENADIER",
    hacks = {
      bot_pacification_hack = {
        text = locale.gettext("The %s deploys a pacification hack!"),
        weight = 200,
        ammo_share = 1,
      },
      bot_flashbang_hack = { text = locale.gettext("The %s deploys a flashbang hack!"), weight = 200, ammo_share = 1 },
      bot_gasbomb_hack = { text = locale.gettext("The %s deploys a tear gas hack!"), weight = 200, ammo_share = 1 },
      bot_c4_hack = { text = locale.gettext("The %s buzzes and deploys a C-4 hack!"), weight = 25, ammo_share = 1 },
    },
  })
  return true
end

---@param params MonsterAttackParams
function attacks.GRENADIER_ELITE(params)
  local monster = params.monster
  if monster:attitude_to(gapi.get_avatar()) == Attitude.Friendly then return false end
  monster:deploy_hack({
    attack = "GRENADIER_ELITE",
    hacks = {
      bot_grenade_hack = { text = locale.gettext("The %s deploys a grenade hack!"), weight = 200, ammo_share = 1 },
      bot_flashbang_hack = { text = locale.gettext("The %s deploys a flashbang hack!"), weight = 200, ammo_share = 1 },
      bot_gasbomb_hack = { text = locale.gettext("The %s deploys a tear gas hack!"), weight = 200, ammo_share = 1 },
      bot_c4_hack = { text = locale.gettext("The %s buzzes and deploys a C-4 hack!"), weight = 25, ammo_share = 0.75 },
      bot_mininuke_hack = {
        text = locale.gettext("A klaxon blares from %s as it deploys a mininuke hack!"),
        weight = 4,
        ammo_share = 0.75,
      },
    },
  })
  return true
end

-- The ways a beam can go, clockwise from north. `SL_DIR` counts from 0.
local beam_steps = {
  { x = 0, y = -1 },
  { x = 1, y = -1 },
  { x = 1, y = 0 },
  { x = 1, y = 1 },
  { x = 0, y = 1 },
  { x = -1, y = 1 },
  { x = -1, y = 0 },
  { x = -1, y = -1 },
}
-- The settings that allow a beam to prefer a direction.
local preferences = { [0] = "SL_PREFER_UP", [2] = "SL_PREFER_RIGHT", [4] = "SL_PREFER_DOWN", [6] = "SL_PREFER_LEFT" }

---@param x integer
---@return integer
local function sign(x) return x > 0 and 1 or x < 0 and -1 or 0 end

---Gives each lamp an item that holds its settings. The lamps look away from other searchlights.
---@param opts { lamps: integer }
function Monster:set_up_lamps(opts)
  local pos = self:get_pos_ms()
  local blocked = {}
  for _, other in ipairs(gapi.get_monsters_if({ type_ids = { mon_searchlight } })) do
    local at = other:get_pos_ms()
    local dx, dy = at.x - pos.x, at.y - pos.y
    if at.z == pos.z and math.abs(dx) <= 24 and math.abs(dy) <= 24 then
      if dx < 0 then blocked.SL_PREFER_LEFT = true end
      if dx > 0 then blocked.SL_PREFER_RIGHT = true end
      if dy < 0 then blocked.SL_PREFER_UP = true end
      if dy > 0 then blocked.SL_PREFER_DOWN = true end
    end
  end
  local age = gapi.current_turn() - gapi.start_of_cataclysm()
  for _ = 1, opts.lamps do
    local settings = gapi.create_old_item({ type = item_searchlight_settings, age = age })
    for _, key in pairs(preferences) do
      settings:set_var_str(key, blocked[key] and "FALSE" or "TRUE")
    end
    settings:set_var_num("SL_SPOT_X", 0)
    settings:set_var_num("SL_SPOT_Y", 0)
    self:add_detached_item(settings)
  end
end

---Sometimes turns a lamp to another direction.
---@param settings Item
local function turn_lamp(settings)
  if not one_in(5) then return end
  if not one_in(5) then
    settings:set_var_num("SL_DIR", gapi.rng(0, 7))
    return
  end
  local preferred = gapi.rng(0, 3) * 2
  local key = preferences[preferred]
  if key and settings:get_var_str(key, "") == "TRUE" then settings:set_var_num("SL_DIR", preferred) end
end

---Moves the light of one lamp towards the avatar, or on its way if the monster does not see them.
---@param settings Item
function Monster:sweep(settings)
  local pos, avatar_pos = self:get_pos_ms(), gapi.get_avatar():get_pos_ms()
  local dx = whole(settings:get_var_num("SL_SPOT_X", 0))
  local dy = whole(settings:get_var_num("SL_SPOT_Y", 0))
  local sees_avatar = self:sees(gapi.get_avatar())
  local i = 0
  -- The limit is rolled again for each step.
  while i < gapi.rng(1, 2) do
    if sees_avatar then
      dx = dx + sign(avatar_pos.x - pos.x - dx)
      dy = dy + sign(avatar_pos.y - pos.y - dy)
    else
      local step = beam_steps[whole(settings:get_var_num("SL_DIR", 0)) + 1]
      if step then
        dx, dy = dx + step.x, dy + step.y
      end
    end
    if common.tile_distance(TripointBubMs.new(pos.x + dx, pos.y + dy, pos.z), pos) > 50 then
      dx, dy = dx - sign(dx), dy - sign(dy)
    end
    i = i + 1
  end
  settings:set_var_num("SL_SPOT_X", dx)
  settings:set_var_num("SL_SPOT_Y", dy)
  local spot = TripointBubMs.new(pos.x + dx, pos.y + dy, pos.z)
  gapi.get_map():add_field_at(spot, FieldTypeId.new("fd_spotlight"):int_id(), 1, TimeDuration.from_turns(0))
end

---@param params MonsterAttackParams
function attacks.SEARCHLIGHT(params)
  local monster = params.monster
  -- Damage breaks its lamps.
  local lamps = 3
  if monster:get_hp() < monster:get_hp_max() then lamps = lamps - 1 end
  if monster:get_hp() < monster:get_hp_max() // 3 then lamps = lamps - 1 end
  if #monster:get_items() == 0 then monster:set_up_lamps({ lamps = lamps }) end

  -- battery charge from the generator is enough for some time of work
  if gapi.once_every(TimeDuration.from_minutes(10)) then
    local generators = gapi.get_map():find_tiles({ pos = monster:get_pos_ms(), radius = 24, terrain = ter_generator })
    if #generators == 0 then
      for _, settings in ipairs(monster:get_items()) do
        settings:set_var_str("SL_POWER", "OFF")
      end
      return true
    end
  end

  local items = monster:get_items()
  for i = 1, lamps do
    local settings = items[i]
    if not settings or settings:get_var_str("SL_POWER", "") == "OFF" then return true end
    turn_lamp(settings)
    monster:sweep(settings)
  end
  return true
end

return common.with_conditions(attacks, when)
