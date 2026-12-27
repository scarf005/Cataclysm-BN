-- Uses of grenades, firecrackers and other things with a fuse, by the id that items name in `use_action`.

require("lua/lib/methods")
local helpers = require("lua/iuse/helpers")
local read = require("lua/iuse/read_options")
local one_in = helpers.one_in

local fd_acid = FieldTypeId.new("fd_acid")
local fd_fire = FieldTypeId.new("fd_fire")
local fd_incendiary = FieldTypeId.new("fd_incendiary")
local item_debug_grenade_act = ItypeId.new("debug_grenade_act")
local item_fire = ItypeId.new("fire")
local item_firecracker_act = ItypeId.new("firecracker_act")
local item_firecracker_pack_act = ItypeId.new("firecracker_pack_act")
local mon_duck = MonsterTypeId.new("mon_duck")
local morale_nofire = MoraleTypeDataId.new("morale_pyromania_nofire")
local morale_startfire = MoraleTypeDataId.new("morale_pyromania_startfire")
local species_insect = SpeciesTypeId.new("INSECT")
local trait_pyromania = MutationBranchId.new("PYROMANIA")

local max_skill = 10
local no_age = TimeDuration.from_turns(0)

local uses = {}

---@param opts { pos: TripointBubMs, volume: string, category: string, text: string, id: string, variant: string }
local sound = function(opts)
  gapi.sound({
    pos = opts.pos,
    volume = opts.volume,
    category = opts.category,
    text = opts.text,
    id = opts.id,
    variant = opts.variant,
  })
end

---@param pos TripointBubMs
---@param volume string
local hiss = function(pos, volume)
  sound({ pos = pos, volume = volume, category = "alarm", text = locale.gettext("ssss…"), id = "misc", variant = "lit_fuse" })
end

---@param pos TripointBubMs
---@param volume string
local bang = function(pos, volume)
  sound({ pos = pos, volume = volume, category = "combat", text = locale.gettext("Bang!"), id = "explosion", variant = "small" })
end

---Leaves a field on the tiles up to `radius` away.
---@param opts { pos: TripointBubMs, field: FieldTypeId, radius: integer, intensity: fun(): integer }
local spread = function(opts)
  local map = gapi.get_map()
  local field = opts.field:int_id()
  for _, tile in ipairs(map:points_in_radius(opts.pos, opts.radius)) do
    map:add_field_at(tile, field, opts.intensity(), no_age)
  end
end

function Character:enjoy_fire()
  if not self:has_trait(trait_pyromania) then return end
  self:add_morale(morale_startfire, 15, 15, TimeDuration.from_hours(8), TimeDuration.from_hours(6), false)
  self:rem_morale(morale_nofire)
  self:tell({ kind = MsgType.good, text = locale.gettext("Fire…  Good…") })
end

---@param params ItemUseParams
uses.FIRECRACKER = function(params)
  local user, item = params.user, params.item
  if user:is_kept_by_diving() then return 0 end
  if not user:use_charges_if_avail(item_fire, 1) then
    user:tell({ kind = MsgType.info, text = locale.gettext("You need a source of fire!") })
    return 0
  end
  user:tell({ text = locale.gettext("You light the firecracker.") })
  item:convert(item_firecracker_act)
  item.charges = 2
  item:activate()
  return item:charges_per_use()
end

---@param params ItemUseParams
local bang_when_burnt_down = function(params)
  if params.item.charges == 0 then bang(params.pos, "80 dB") end
end

uses.FIRECRACKER_ACT = {
  ---@param params ItemUseParams
  use = function(params)
    local item = params.item
    if item.charges > 0 then
      local text = locale.gettext("You've already lit the %s, try throwing it instead.")
      params.user:tell({ kind = MsgType.info, text = string.format(text, item:full_name()) })
      return 0
    end
    bang_when_burnt_down(params)
    return 0
  end,
  ---@param params ItemUseParams
  on_tick = function(params)
    hiss(params.pos, "40 dB")
    bang_when_burnt_down(params)
  end,
}

---@param params ItemUseParams
uses.FIRECRACKER_PACK = function(params)
  local user, item = params.user, params.item
  if user:is_kept_by_diving() then return 0 end
  if not user:has_charges(item_fire, 1) then
    user:tell({ kind = MsgType.info, text = locale.gettext("You need a source of fire!") })
    return 0
  end
  user:tell({ text = locale.gettext("You light the pack of firecrackers.") })
  item:convert(item_firecracker_pack_act)
  item.charges = 26
  item:set_age(no_age)
  item:activate()
  -- It has become a new item, which keeps all its charges.
  return 0
end

---The fuse burns for two turns. Then a few firecrackers go off each turn.
---@param params ItemUseParams
local burn_pack = function(params)
  local item, pos = params.item, params.pos
  if item:age() < TimeDuration.from_turns(2) then
    hiss(pos, "30 dB")
    item:mod_damage(1000)
  elseif item.charges > 0 then
    local count = math.min(gapi.rng(4, 6), item.charges)
    for _ = 1, count do
      bang(pos, "80 dB")
    end
    item.charges = item.charges - count
  end
  if item.charges == 0 then item.charges = -1 end
end

uses.FIRECRACKER_PACK_ACT = {
  ---@param params ItemUseParams
  use = function(params)
    burn_pack(params)
    return 0
  end,
  on_tick = burn_pack,
}

---@param params ItemUseParams
uses.MOLOTOV_LIT = function(params)
  local user, pos = params.user, params.pos
  if gapi.is_carrying(user, params.item) and not gapi.query_yn(locale.gettext("Really smash it on yourself?")) then
    user:tell({ kind = MsgType.info, text = locale.gettext("You should probably throw it instead.") })
    return 0
  end
  spread({
    pos = pos,
    field = fd_fire,
    radius = 1,
    intensity = function()
      local intensity = one_in(3) and 2 or 1
      return one_in(5) and intensity + 1 or intensity
    end,
  })
  user:enjoy_fire()
  return 1
end

---@param params ItemUseParams
local spill_acid = function(params)
  if gapi.is_carrying(params.user, params.item) then return 0 end
  params.item.charges = -1
  spread({ pos = params.pos, field = fd_acid, radius = 1, intensity = function() return 3 end })
  return 1
end

uses.ACIDBOMB_ACT = { use = spill_acid, on_tick = function(params) spill_acid(params) end }

---@param params ItemUseParams
local burn_when_run_down = function(params)
  if params.item.charges ~= 0 then return end
  local user, pos, map = params.user, params.pos, gapi.get_map()
  local fire = fd_fire:int_id()
  for _ = 1, gapi.rng(3, 5) do
    local target = pos + PointRelMs.new(gapi.rng(-5, 5), gapi.rng(-5, 5))
    for _, tile in ipairs(gapi.line_to(pos, target, 0)) do
      map:add_field_at(tile, fire, gapi.rng(0, 2), no_age)
    end
  end
  gapi.explosion({ pos = pos, damage = 1, radius = 1.31, fire = true, source = user })
  spread({ pos = pos, field = fd_incendiary, radius = 2, intensity = function() return 3 end })
  user:enjoy_fire()
end

uses.GRENADE_INC_ACT = {
  ---@param params ItemUseParams
  use = function(params)
    if params.item.charges > 0 then
      local text = locale.gettext("You've already released the handle, try throwing it instead.")
      params.user:tell({ kind = MsgType.info, text = text })
      return 0
    end
    burn_when_run_down(params)
    return 0
  end,
  ---@param params ItemUseParams
  on_tick = function(params)
    sound({
      pos = params.pos,
      volume = "40 dB",
      category = "alarm",
      text = locale.gettext("Tick!"),
      id = "misc",
      variant = "bomb_ticking",
    })
    burn_when_run_down(params)
  end,
}

---Goes off once it lies in a fire.
---@param params ItemUseParams
local put_out_fire = function(params)
  local pos, map = params.pos, gapi.get_map()
  local fire = fd_fire:int_id()
  if not map:has_field_at(pos, fire) then
    params.item:deactivate()
    return 0
  end
  bang(pos, "90 dB")
  map:mod_field_int_at(pos, fire, -2)
  for _, tile in ipairs(map:points_in_radius(pos, 1)) do
    if tile ~= pos and map:is_passable(tile) then map:mod_field_int_at(tile, fire, -gapi.rng(0, 2)) end
  end
  return 1
end

uses.THROWABLE_EXTINGUISHER_ACT = { use = put_out_fire, on_tick = function(params) put_out_fire(params) end }

---@param params ItemUseParams
uses.DEBUG_GRENADE = function(params)
  local item = params.item
  params.user:tell({ text = string.format(locale.gettext("You pull the pin on the %s."), item:full_name()) })
  item:convert(item_debug_grenade_act)
  item.charges = 5
  item:activate()
  return item:charges_per_use()
end

---Raises or lowers a skill at random by one level.
---@param opts { by: 1 | -1 }
function Character:shift_random_skill(opts)
  local skill = gapi.random_skill()
  if skill:is_null() then return end
  local level = self:get_skill_level(skill) + opts.by
  if level >= 0 and level <= max_skill then self:mod_skill_level(skill, opts.by) end
end

---Raises or lowers every stat by up to half of it.
---@param opts { direction: 1 | -1 }
function Character:shift_stats(opts)
  ---@param stat integer
  local share = function(stat) return opts.direction * gapi.rng(0, stat // 2) end
  self:mod_base_stats({
    strength = share(self:get_str_base()),
    dexterity = share(self:get_dex_base()),
    intelligence = share(self:get_int_base()),
    perception = share(self:get_per_base()),
  })
end

---@param change fun(hp: integer): integer
function Character:change_all_hp(change)
  self:recalc_hp()
  for _, part in ipairs(self:get_all_body_parts(false)) do
    local hp = self:get_part_hp_cur(part)
    if hp > 0 then self:set_part_hp_cur(part, math.min(change(hp), self:get_part_hp_max(part))) end
  end
end

---A number between `low` and `high`, both in thousandths.
---@param opts { low: integer, high: integer }
---@return number
local factor = function(opts) return gapi.rng(opts.low, opts.high) / 1000 end

---Removes up to four mutations, as a purifier does.
function Character:purify()
  -- A copy, because one cannot take entries out of a list of the engine.
  local left = {}
  for _, mutation in ipairs(self:get_unlocked_mutations()) do
    table.insert(left, mutation)
  end
  if #left == 0 then
    self:tell({ text = locale.gettext("You feel cleansed.") })
    return
  end
  for _ = 1, math.min(4, gapi.rng(1, #left)) do
    local mutation = table.remove(left, gapi.rng(1, #left))
    if mutation:obj().purifiable then
      self:remove_mutation(mutation, false)
    else
      local text = locale.gettext("You feel a slight itching inside, but it passes.")
      self:tell({ kind = MsgType.warning, text = text })
    end
  end
end

local blast_radius = 3

---@param pos TripointBubMs
---@param color string
local flash = function(pos, color) gapi.show_explosion({ pos = pos, radius = blast_radius, color = color }) end

---Calls the function that fits each creature near a tile.
---@param change { pos: TripointBubMs, monster: fun(monster: Monster)?, person: fun(person: Character) }
local for_each_creature = function(change)
  for _, creature in ipairs(gapi.get_map():get_creatures_in_radius(change.pos, blast_radius)) do
    local monster, person = creature:as_monster(), creature:as_character()
    if monster and change.monster then change.monster(monster) end
    if person then change.person(person) end
  end
end

---What a debug grenade can do. `shout` is what it says, and `effect` gets the tile that it lies on
---and who threw it.
---@type { shout: (fun(): string)?, effect: fun(pos: TripointBubMs, user: Character) }[]
local debug_effects = {
  {
    shout = function() return locale.gettext("BUGFIXES!") end,
    effect = function(pos, user)
      flash(pos, "light_cyan")
      -- The filter takes a circle around a creature, so this asks for one that holds the whole blast.
      local range = (assert(pos:square_dist(user:get_pos_ms())) + blast_radius) * math.sqrt(3)
      for _, monster in ipairs(gapi.get_monsters_if({ within_range_of = { range = range, monsters = { user } } })) do
        local near = monster:get_pos_ms()
        local distance = near.z == pos.z and near:square_dist(pos)
        if
          distance
          and distance <= blast_radius
          and (monster:in_species(species_insect) or monster:is_hallucination())
        then
          -- So far below zero, it leaves no corpse.
          monster:set_hp(-9999)
          monster:die(nil)
        end
      end
    end,
  },
  {
    shout = function() return locale.gettext("BUFFS!") end,
    effect = function(pos)
      flash(pos, "green")
      for_each_creature({
        pos = pos,
        monster = function(monster)
          monster:set_speed_base(math.floor(monster:get_speed_base() * factor({ low = 1100, high = 2000 })))
          monster:set_hp(math.floor(monster:get_hp() * factor({ low = 1100, high = 2000 })))
        end,
        person = function(person)
          person:shift_stats({ direction = 1 })
          if person:is_avatar() then
            person:change_all_hp(function(hp) return math.floor(hp * factor({ low = 1000, high = 1200 })) end)
          end
          person:shift_random_skill({ by = 1 })
        end,
      })
    end,
  },
  {
    shout = function() return locale.gettext("NERFS!") end,
    effect = function(pos)
      flash(pos, "red")
      for_each_creature({
        pos = pos,
        monster = function(monster)
          monster:set_speed_base(gapi.rng(0, monster:get_speed_base()))
          monster:set_hp(gapi.rng(1, monster:get_hp()))
        end,
        person = function(person)
          person:shift_stats({ direction = -1 })
          if person:is_avatar() then person:change_all_hp(function(hp) return gapi.rng(1, hp) end) end
          person:shift_random_skill({ by = -1 })
        end,
      })
    end,
  },
  {
    shout = function() return locale.gettext("REVERTS!") end,
    effect = function(pos)
      flash(pos, "pink")
      for_each_creature({
        pos = pos,
        monster = function(monster)
          monster:set_speed_base(monster:get_type():obj().speed)
          monster:set_hp(monster:get_hp_max())
          monster:clear_effects()
        end,
        person = function(person)
          person:revert_environmental_effects()
          if person:is_avatar() then person:purify() end
        end,
      })
    end,
  },
  {
    shout = function() return locale.gettext("BEES!") end,
    effect = function(pos)
      flash(pos, "yellow")
      for _, tile in ipairs(gapi.get_map():points_in_radius(pos, blast_radius)) do
        if one_in(5) and not gapi.get_creature_at(tile) then gapi.place_critter_at(mon_duck, tile) end
      end
    end,
  },
  {
    effect = function(pos)
      gapi.add_msg(MsgType.info, locale.gettext('"EEPY!"'))
      flash(pos, "magenta")
      for_each_creature({
        pos = pos,
        person = function(person) person:fall_asleep(TimeDuration.from_minutes(5)) end,
      })
    end,
  },
}

---@param params ItemUseParams
local go_off_when_run_down = function(params)
  if params.item.charges ~= 0 then return end
  local chosen = assert(debug_effects[gapi.rng(1, #debug_effects)])
  if chosen.shout then
    sound({
      pos = params.pos,
      volume = "120 dB",
      category = "electronic_speech",
      text = chosen.shout(),
      id = "speech",
      variant = params.item:get_type():str(),
    })
  end
  chosen.effect(params.pos, params.user)
end

uses.DEBUG_GRENADE_ACT = {
  ---@param params ItemUseParams
  use = function(params)
    local item = params.item
    if item.charges > 0 then
      local text = locale.gettext("You've already pulled the %s's pin, try throwing it instead.")
      params.user:tell({ kind = MsgType.info, text = string.format(text, item:full_name()) })
      return 0
    end
    go_off_when_run_down(params)
    return item:charges_per_use()
  end,
  ---@param params ItemUseParams
  on_tick = function(params)
    sound({
      pos = params.pos,
      volume = "40 dB",
      category = "electronic_speech",
      text = locale.gettext("Merged!"),
      id = "speech",
      variant = params.item:get_type():str(),
    })
    go_off_when_run_down(params)
  end,
}

---Collect the tiles before placing fields so that smoke cannot block its own spread.
---@param params ItemUseParams
local function gas_cloud(params)
  local opts, pos, map = params.options, params.pos, gapi.get_map()
  local field = opts.fields_type
  if opts.fields_radius < 0 or not field or not field:is_valid() or field:is_null() then return end
  local tiles = {}
  local nearby = gapi.closest_points_first(pos, opts.fields_radius)
  for _, tile in ipairs(nearby) do
    if map:is_passable(tile) and (tile == pos or map:clear_path({ from = pos, to = tile, range = opts.fields_radius, cost_min = 1, cost_max = 100 })) then
      tiles[#tiles + 1] = TripointBubMs.new(tile.x, tile.y, tile.z)
    end
  end
  local maximum = opts.fields_max_intensity == 0 and gapi.max_field_intensity(field) or opts.fields_max_intensity
  for _, tile in ipairs(tiles) do
    map:add_field_at(tile, field:int_id(), gapi.rng(opts.fields_min_intensity, maximum), TimeDuration.from_turns(1))
  end
  -- The original condition also succeeds for any cloud while fd_incendiary exists.
  if params.item:activated_by_avatar() and (field == fd_fire or fd_incendiary:is_valid()) then gapi.get_avatar():enjoy_fire() end
end

---@param params ItemUseParams
local function detonate(params)
  if params.item.charges ~= 0 then return end
  local opts, pos, map = params.options, params.pos, gapi.get_map()
  if opts.explosion then params.item:detonate({ pos = pos, blast = opts.explosion }) end
  if opts.draw_explosion_radius >= 0 then
    gapi.show_explosion({ pos = pos, radius = opts.draw_explosion_radius, color = opts.draw_explosion_color })
  end
  if opts.do_flashbang then gapi.flashbang_at(pos, opts.flashbang_player_immune) end
  gas_cloud(params)
  if opts.scrambler_blast_radius >= 0 then
    for _, tile in ipairs(map:points_in_radius(pos, opts.scrambler_blast_radius)) do gapi.scrambler_blast(tile) end
  end
  if opts.emp_blast_radius >= 0 then
    for _, tile in ipairs(map:points_in_radius(pos, opts.emp_blast_radius)) do gapi.emp_blast(tile) end
  end
end

---@type IuseFunctionTable
uses.explosion = {
  read = function(given)
    local opts = read.with_integer_defaults(given, {
      draw_explosion_radius = -1, draw_explosion_color = "white",
      do_flashbang = false, flashbang_player_immune = false,
      fields_radius = -1, fields_min_intensity = 1, fields_max_intensity = 0,
      emp_blast_radius = -1, scrambler_blast_radius = -1,
      sound_msg = "", no_deactivate_msg = "",
    })
    if opts.fields_radius > 0 and not given.fields_type then error("missing fields_type", 0) end
    if given.fields_type then opts.fields_type = FieldTypeId.new(given.fields_type) end
    -- The engine parses both formats of explosion data and sound volumes, including legacy numbers.
    if given.explosion ~= nil then opts.explosion = read.optional_table(given, "explosion") end
    opts.sound_volume = given.sound_volume or -1
    opts.relative, opts.proportional = given.relative, given.proportional
    return opts
  end,
  check = function(params)
    local field = params.options.fields_type
    if field and not field:is_valid() then return "invalid field type " .. field:str() end
  end,
  use = function(params)
    local user, item, opts = params.user, params.item, params.options
    if item.charges > 0 then
      if gapi.is_carrying(user, item) then
        local custom = opts.no_deactivate_msg ~= ""
        local text = custom and locale.gettext(opts.no_deactivate_msg) or locale.gettext("You've already set the %s's timer you might want to get away from it.")
        user:tell({ kind = custom and MsgType.info or MsgType.warning, text = helpers.fill(text, item:full_name()) })
      end
      return 0
    end
    detonate(params)
    return 1
  end,
  on_tick = function(params)
    local opts = params.options
    params.item:record_fuse(params.pos)
    if opts.sound_volume >= 0 then
      gapi.sound({
        pos = params.pos, volume = opts.sound_volume .. " dB", category = "alarm", movement = true,
        text = opts.sound_msg == "" and locale.gettext("Tick.") or locale.gettext(opts.sound_msg),
        id = "misc", variant = "bomb_ticking",
      })
    end
    detonate(params)
  end,
  info = function(params)
    local opts, lines = params.options, {}
    if opts.explosion and opts.explosion.damage > 0 then
      lines[#lines + 1] = { category = "TOOL", text = locale.gettext("Blast damage at epicenter: "), value = opts.explosion.damage }
      lines[#lines + 1] = { category = "TOOL", text = locale.gettext("Blast radius: "), value = math.modf(opts.explosion.radius) }
    end
    if opts.fragment_range then
      lines[#lines + 1] = { category = "TOOL", text = locale.gettext("Shrapnel damage: "), value = opts.fragment_damage }
      lines[#lines + 1] = { category = "TOOL", text = locale.gettext("Shrapnel range: "), value = opts.fragment_range }
    end
    return lines
  end,
}

return uses
