-- Shared death functions. Other deaths call the methods directly, even when a mod replaces NORMAL or BROKEN.
local common = require("lua/monster_attacks/common")
local effect_no_ammo = EffectTypeId.new("no_ammo")
local effect_onfire = EffectTypeId.new("onfire")
local effect_pacified = EffectTypeId.new("pacified")
local overkill = EnchantmentValueId.new("OVERKILL")
local zombie = SpeciesTypeId.new("ZOMBIE")
local gibbed = JsonFlagId.new("GIBBED")

---Keep the rounding of the original damage thresholds and item counts.
---@param value number
local function float(value) return (string.unpack("f", string.pack("f", value))) end

---@param monster Monster
local function bursts(monster)
  for _, id in ipairs(monster:get_type():obj():get_death_functions()) do
    if id == "SPLATTER" then return true end
  end
  return false
end

---@param monster Monster
---@param overflow number
local function damage(monster, overflow)
  return float(2.5 * math.max(overflow, 0) / math.max(monster:get_hp_max(), 1))
end

---@param monster Monster
---@param variant string
local function sound(monster, variant)
  local volume = variant == "zombie_death" and "75 dB" or "90 dB"
  gapi.play_variant_sound("mon_death", variant, gapi.get_heard_volume(monster:get_pos_ms(), volume), true)
end

---@param monster Monster
---@param level integer? nil for a gibbed corpse
local function leave_body(monster, level)
  local burnt = level and monster:has_effect(effect_onfire) and (monster:get_hp_max() // 2) * (level + 1) or 0
  local body = monster:make_corpse(burnt)
  body:set_damage(level or 4000)
  if not level then
    body:set_flag(gibbed)
  elseif monster:has_effect(effect_pacified) and monster:in_species(zombie) then
    body:set_var_str("zlave", common.one_in(2) and "zlave" or "mutilated")
  end
  if monster:has_effect(effect_no_ammo) then body:set_var_str("no_ammo", "no_ammo") end
  if level then monster:pack_corpse(body) end
  gapi.get_map():add_item(monster:get_pos_ms(), body)
end

---@class ChunkFlight
---@field start TripointBubMs
---@field distance integer
---@field blood FieldTypeId?
---@field gibs FieldTypeId?

---Follow the line around vehicle corners. A wall on the very first step destroys the pile.
---@param flight ChunkFlight
---@return TripointBubMs?
local function landing(flight)
  local map, start, d = gapi.get_map(), flight.start, flight.distance
  local target = TripointBubMs.new(start.x + gapi.rng(-d, d), start.y + gapi.rng(-d, d), start.z)
  local path = gapi.line_to(start, target, 0)
  local previous, index = start, 1
  while index <= #path do
    local point = assert(path[index])
    local blocked = map:is_obstructed_by_vehicle(previous, point)
    if blocked then point = common.corner(previous, point) end
    if common.one_in(2) and flight.blood then
      map:splatter({ pos = point, type = flight.blood, amount = 1 })
    elseif flight.gibs then
      map:splatter({ pos = point, type = flight.gibs, amount = gapi.rng(1, index) })
    end
    if not map:is_passable(point) then
      map:bash_tile({ pos = point, strength = d })
      if not map:is_passable(point) then
        if index == 1 then return nil end
        local last = assert(path[index - 1])
        return TripointBubMs.new(last.x, last.y, last.z)
      end
    end
    if not blocked then index = index + 1 end
    previous = point
  end
  return target
end

---@param monster Monster
---@param flight ChunkFlight
local function scatter(monster, flight)
  local weight = monster:get_weight():to_gram()
  local ratio = float(float(math.max(0, -monster:get_hp()) / math.max(1, monster:get_hp_max())) + 1)
  local harvest = monster:get_type():obj():get_harvest()
  for _, entry in ipairs(harvest) do
    if entry.type == "flesh" or entry.type == "bone" then
      local id = entry:get_item()
      local grams = id and id:is_valid() and id:obj().weight:to_gram() or 0
      if id and grams > 0 then
        local share = float(float(entry.mass_ratio / ratio) / 10)
        local count = math.floor(float(float(share * weight) / grams))
        local pile = math.max(1, count // (flight.distance - 1))
        for _ = 1, count, pile do
          local pos = landing(flight)
          if pos then gapi.get_map():create_item_at(pos, id, pile) end
        end
      end
    end
  end
end

---@param monster Monster
---@param forced boolean
local function splatter(monster, forced)
  local map, kind, pos = gapi.get_map(), monster:get_type():obj(), monster:get_pos_ms()
  local hp, overflow = math.max(1, monster:get_hp_max()), math.max(0, -monster:get_hp())
  local severity = damage(monster, overflow)
  local pulverized = forced or (severity > 5 and overflow > monster:get_hp_max())
  local blood, gibs = kind:get_blood_type(), kind:get_gib_type()
  if monster:is_hallucination() then blood, gibs = nil, nil end
  local allowed = not kind:has_flag(MonsterFlag.NOGIB)
  if allowed then
    local area = map:points_in_radius(pos, 1)
    local count = math.min(math.floor(severity) - 1, 1 + hp // 5)
    if pulverized and kind.size >= MonsterSize.MEDIUM then
      count = count + gapi.rng(1, 6)
      sound(monster, "zombie_gibbed")
    end
    for i = 1, count do
      -- Both rolls use the gib field. The first also requires blood.
      if blood then
        local tile, amount = area[gapi.rng(1, #area)], gapi.rng(1, i)
        if gibs then map:splatter({ pos = tile, type = gibs, amount = amount }) end
      end
      if gibs then map:splatter({ pos = area[gapi.rng(1, #area)], type = gibs, amount = 1 }) end
    end
  end
  -- The old gib weight roll affects subsequent random draws, including the scatter distance.
  gapi.rng(0, math.floor(monster:get_weight():to_gram() / 100 * float(float(overflow / hp) + 1) + 0.5))
  if allowed and pulverized then
    scatter(monster, { start = pos, blood = blood, gibs = gibs, distance = gapi.rng(2, 4) })
    leave_body(monster)
  end
end

function Monster:leave_corpse()
  if self:suppress_corpse() then return end
  if self:in_species(zombie) then sound(self, "zombie_death") end
  if self:is_seen() then gapi.add_msg(MsgType.good, common.fill(locale.gettext("The %s dies!"), self:name(1))) end
  local overflow = -self:get_hp()
  local killer = self:get_killer()
  local who = killer and killer:as_character()
  if who then overflow = float(overflow + who:bonus_from_enchantments(overflow, overkill)) end
  local severity = damage(self, overflow)
  self:bleed()
  if severity <= 5 or overflow <= self:get_hp_max() then leave_body(self, math.floor(float(severity * 1000))) end
  if not bursts(self) then splatter(self, false) end
end

---@param monster Monster
---@param id ItypeId
local function drop_ammo(monster, id)
  local count = monster:get_ammo(id) or 0
  if count <= 0 or not id:is_valid() then return end
  local map, pos = gapi.get_map(), monster:get_pos_ms()
  local mag = monster:magazine_for(id)
  if not mag then
    map:spawn_items({ pos = pos, item = id, count = count, charges = 1 })
    return
  end
  local capacity = mag:obj():slot_magazine().capacity
  local magazines = {}
  while count > 0 do
    local loaded = gapi.create_item(mag, -1)
    loaded:ammo_set(id, math.min(count, capacity))
    magazines[#magazines + 1] = loaded
    count = count - capacity
  end
  for _, loaded in ipairs(magazines) do map:add_item(pos, loaded) end
end

function Monster:leave_wreck()
  if self:suppress_corpse() then return end
  local id = ItypeId.new("broken_" .. self:get_type():str():gsub("^mon_", ""))
  if not id:is_valid() then return end
  local wreck = gapi.create_item(id, -1)
  wreck:set_damage(math.floor(float(damage(self, -self:get_hp()) * 1000)))
  local destroyed = wreck:get_damage() >= wreck:get_max_damage()
  gapi.get_map():add_item(self:get_pos_ms(), wreck)
  if self:get_type():obj():has_flag(MonsterFlag.DROPS_AMMO) then
    local seen = {}
    for _, slot in ipairs(self:ammo_slots()) do
      for _, round in ipairs(slot.rounds) do
        if not seen[round:str()] then
          drop_ammo(self, round)
          seen[round:str()] = true
        end
      end
    end
  end
  if gapi.get_avatar():sees(self:get_pos_ms()) then
    local text = destroyed and locale.gettext("The %s is destroyed!") or locale.gettext("The %s collapses!")
    gapi.add_msg(MsgType.good, common.fill(text, self:name(1)))
  end
end

---@type table<string, fun(params: MonsterDeathParams)>
local deaths = {
  NORMAL = function(params) params.monster:leave_corpse() end,
  SPLATTER = function(params) splatter(params.monster, bursts(params.monster)) end,
  BROKEN = function(params) params.monster:leave_wreck() end,
}

return deaths
