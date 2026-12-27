local fill = require("lua/iuse/helpers").fill
local read = require("lua/iuse/read_options")

---@class PlaceMonsterOptions
---@field monster_id MonsterTypeId
---@field moves integer
---@field place_randomly boolean
---@field difficulty integer
---@field skills table<string, SkillId>
---@field friendly_msg string
---@field hostile_msg string
---@field is_pet boolean

---@param given table
local function options(given)
  local opts = read.with_integer_defaults(given, {
    place_randomly = false, moves = 100, difficulty = 0, is_pet = false, friendly_msg = "", hostile_msg = "",
  })
  opts.monster_id = MonsterTypeId.new(read.required_text(given, "monster_id"))
  opts.skills = {}
  for _, skill in ipairs(read.optional_table(given, "skills")) do
    opts.skills[skill] = SkillId.new(skill)
  end
  return opts
end

---Each starting ammo slot accepts several rounds in a fixed order. Empty the slot before loading it.
---@param user Character
---@param monster Monster
local function load_ammo(user, monster)
  if monster:has_flag(MonsterFlag.INTERIOR_AMMO) then return end
  local age = gapi.current_turn() - gapi.start_of_cataclysm()
  for _, slot in ipairs(monster:ammo_slots()) do
    for _, id in ipairs(slot.rounds) do monster:set_ammo(id, 0) end
    local left = slot.capacity
    for _, id in ipairs(slot.rounds) do
      if left <= 0 then break end
      local ammo = gapi.create_old_item({ type = id, age = age })
      local amount = math.min(user:charges_of(id), left)
      if amount > 0 then
        ammo.charges = amount
        user:use_charges(id, amount)
        local text = locale.vgettext("You load %1$d x %2$s round into the %3$s.", "You load %1$d x %2$s rounds into the %3$s.", amount)
        user:tell({ text = fill(text, amount, ammo:type_name(amount), monster:name(1)) })
        monster:set_ammo(id, amount)
        left = left - amount
      end
    end
    if left == slot.capacity then
      local text = locale.gettext("If you had standard factory-built %1$s bullets, you could load the %2$s.")
      user:tell({ kind = MsgType.info, text = fill(text, gapi.create_old_item({ type = slot.id, age = age }):type_name(2), monster:name(1)) })
    end
  end
end

---@param params ItemUseParams
local function deploy(params)
  local user, item = params.user, params.item
  ---@type PlaceMonsterOptions
  local opts = params.options
  local override = item:has_var("place_monster_override")
  local id = override and MonsterTypeId.new(item:get_var_str("place_monster_override", "")) or opts.monster_id
  if not id:is_valid() then return 0 end
  if item:has_flag(JsonFlagId.new("RADIO_MOD")) then item:activate() end
  local around = opts.place_randomly or item:is_active()
  local origin = item:is_active() and params.pos or user:get_pos_ms()
  local name, cancelled = "", false
  local monster = item:deploy_monster({
    type = id, around = around, no_drops = override,
    ---@param label string
    choose = function(label)
      name = label
      if around then return origin end
      local pos = gapi.choose_adjacent(fill(locale.gettext("Place the %s where?"), label))
      cancelled = pos == nil
      return pos
    end,
  })
  if not monster then
    if cancelled then return 0 end
    local text = around and locale.gettext("There is no adjacent square to release the %s in!") or locale.gettext("You cannot place a %s there.")
    user:tell({ kind = MsgType.info, text = fill(text, name) })
    if around then item:deactivate() end
    return 0
  end
  -- A thrown device already cost moves to throw.
  if not item:is_active() then user:mod_moves(-opts.moves) end
  load_ammo(user, monster)
  local roll = gapi.rng(0, user.int_cur)
  for _, skill in pairs(opts.skills) do roll = roll + user:get_skill_level(skill) end
  local failed = roll < gapi.rng(0, 2 * opts.difficulty * (override and 999 or 1))
  if (failed and not item:has_flag(JsonFlagId.new("SPAWN_FRIENDLY"))) or item:has_flag(JsonFlagId.new("SPAWN_HOSTILE")) then
    user:tell({ kind = MsgType.bad, text = opts.hostile_msg ~= "" and locale.gettext(opts.hostile_msg)
      or fill(locale.gettext("The %s scans you and makes angry beeping noises!"), monster:name(1)) })
  else
    user:tell({ kind = MsgType.warning, text = opts.friendly_msg ~= "" and locale.gettext(opts.friendly_msg)
      or fill(locale.gettext("The %s emits an IFF beep as it scans you."), monster:name(1)) })
    monster.friendly = -1
    if opts.is_pet then monster:add_effect(EffectTypeId.new("pet"), TimeDuration.from_turns(1)) end
  end
  if item:has_var("place_monster_override") then
    item:convert(ItypeId.new("embryo_empty"))
    item:clear_vars()
    item:add_fault(FaultId.new("fault_bionic_nonsterile"))
  end
  if item:has_var("item_label") then monster.unique_name = item:get_var_str("item_label", "") end
  if monster:get_type():str() == "mon_laserturret" and not gapi.get_map():is_in_sunlight(monster:get_pos_ms()) then
    user:tell({ text = locale.gettext("A flashing LED on the laser turret appears to indicate low light.") })
  end
  return 1
end

return { place_monster = { read = options, use = deploy, on_tick = deploy } }
