-- Immediate treatment, the first aid activity and cauterization share the same wound rules.
local fill = require("lua/iuse/helpers").fill
local read = require("lua/iuse/read_options")
require("lua/iuse/doses")

local firstaid = SkillId.new("firstaid")
local activity = ActivityTypeId.new("ACT_FIRSTAID")
local bandaged = EffectTypeId.new("bandaged")
local disinfected = EffectTypeId.new("disinfected")
local bleeding = EffectTypeId.new("bleed")
local bitten = EffectTypeId.new("bite")
local infected = EffectTypeId.new("infected")
local recover = EffectTypeId.new("recover")
local one_turn = TimeDuration.from_turns(1)
local five_minutes = TimeDuration.from_minutes(5):to_turns()
local ten_minutes = TimeDuration.from_minutes(10):to_turns()

---@class HealingOptions
---@field move_cost integer
---@field long_action boolean
---@field limb_power number
---@field head_power number
---@field torso_power number
---@field limb_scaling number
---@field head_scaling number
---@field torso_scaling number
---@field bandages_power number
---@field bandages_scaling number
---@field disinfectant_power number
---@field disinfectant_scaling number
---@field bleed number
---@field bite number
---@field infect number
---@field effects EffectOption[]
---@field used_up_item? { id: string, quantity: integer, charges: integer, flags: string[] }

---@param n number
local function float(n) return (string.unpack("f", string.pack("f", n))) end

---@param n number
local function trunc(n) return n < 0 and math.ceil(n) or math.floor(n) end

---@param given table
---@return HealingOptions
local function load(given)
  if type(given.move_cost) ~= "number" then error("move_cost must be a number", 0) end
  local limb = float(given.limb_power or 0)
  local head = float(given.head_power or float(0.8) * limb)
  local torso = float(given.torso_power or 1.5 * limb)
  local scaling = float(given.limb_scaling or 0.25 * limb)
  local ratio = limb < float(0.0001) and 0 or float(scaling / limb)
  local opts = read.with_defaults(given, {
    move_cost = 100, long_action = false,
    limb_power = limb, head_power = head, torso_power = torso,
    limb_scaling = scaling, head_scaling = ratio * head, torso_scaling = ratio * torso,
    bandages_power = 0, bandages_scaling = 0.25 * (given.bandages_power or 0),
    disinfectant_power = 0, disinfectant_scaling = 0.25 * (given.disinfectant_power or 0),
    bleed = 0, bite = 0, infect = 0,
  })
  for key, value in pairs(opts) do
    if key ~= "move_cost" and type(value) == "number" then opts[key] = float(value) end
  end
  opts.effects = read.effects(given)
  local left = given.used_up_item
  if type(left) == "string" then left = { id = left } end
  if left then
    local item = read.with_defaults(left, { quantity = 1, charges = 1 })
    item.id = read.required_text(left, "id")
    item.flags = type(left.flags) == "string" and { left.flags } or read.optional_table(left, "flags")
    opts.used_up_item = item
  end
  return opts --[[@as HealingOptions]]
end

---@class Treatment
---@field healer Character
---@field patient Character
---@field item Item
---@field options HealingOptions
---@field force? boolean

---@param opts HealingOptions
---@param skill integer
local function powers(opts, skill)
  ---@param base number
  ---@param scaling number
  local function scaled(base, scaling)
    return base > 0 and trunc(float(base + float(scaling * skill))) or trunc(base)
  end
  -- HP bonuses start with whole hit points. Dressing quality keeps the fraction until the end.
  return {
    limbs = scaled(trunc(opts.limb_power), opts.limb_scaling),
    head = scaled(trunc(opts.head_power), opts.head_scaling),
    torso = scaled(trunc(opts.torso_power), opts.torso_scaling),
    bandage = scaled(opts.bandages_power, opts.bandages_scaling),
    disinfect = scaled(opts.disinfectant_power, opts.disinfectant_scaling),
  }
end

---@param patient Character
---@param opts HealingOptions
---@return BodyPartTypeId?
local function most_hurt(patient, opts)
  local highest, best = 0, nil
  for _, limb in ipairs(patient:get_all_body_parts(true)) do
    local part = limb:str_id()
    if (opts.bandages_power > 0 and not patient:has_effect(bandaged, part))
      or (opts.disinfectant_power > 0 and not patient:has_effect(disinfected, part)) then
      local damage = patient:get_part_hp_max(limb) - patient:get_part_hp_cur(limb)
      if damage > 0 and part:is_essential() then damage = damage + 10 end
      ---@param effect EffectTypeId
      ---@param chance number
      local function weighted_turns(effect, chance)
        return trunc(float(chance * patient:get_effect_dur(effect, part):to_turns()))
      end
      damage = trunc(damage + weighted_turns(bleeding, opts.bleed) / five_minutes)
      damage = trunc(damage + weighted_turns(bitten, opts.bite) / ten_minutes)
      damage = trunc(damage + weighted_turns(infected, opts.infect) / ten_minutes)
      if damage > highest then highest, best = damage, part end
    end
  end
  return best
end

---@param job Treatment
---@return BodyPartTypeId?
local function choose(job)
  local healer, patient, opts = job.healer, job.patient, job.options
  if not patient:can_use_heal_item(job.item) then
    patient:add_msg({
      type = MsgType.bad,
      player = locale.gettext("Your biology is not compatible with that item."),
      npc = locale.gettext("<npcname>'s biology is not compatible with that item."),
    })
    return nil
  end
  if healer:is_npc() then return most_hurt(patient, opts) end
  if patient:is_avatar() and healer:has_activity(activity) then
    return BodyPartTypeId.new(assert(healer:get_activity().str_values[1]))
  end
  local title = patient:is_avatar() and locale.gettext("Select a body part for: ") .. job.item:full_name()
    or fill(locale.pgettext("healing", "Select a body part of %1$s for %2$s:"), patient:disp_name(false, true), job.item:full_name())
  local skill = healer:get_skill_level(firstaid)
  local power = powers(opts, skill)
  while true do
    local part = patient:choose_treatment_part({
      title = title, force = job.force or false, precise = skill * 4 + healer:get_per() >= 20,
      limbs = power.limbs, head = power.head, torso = power.torso,
      bleed = opts.bleed, bite = opts.bite, infect = opts.infect,
      bandage = power.bandage, disinfect = power.disinfect,
    })
    if not part then
      if patient:is_avatar() then gapi.add_msg(MsgType.info, locale.gettext("Never mind.")) end
      return nil
    end
    if job.force or (opts.infect > 0 and patient:has_effect(infected, part))
      or (opts.bite > 0 and patient:has_effect(bitten, part))
      or (opts.bleed > 0 and patient:has_effect(bleeding, part))
      or patient:get_part_hp_cur(part:int_id()) < patient:get_part_hp_max(part:int_id()) then
      return part
    end
  end
end

---@param job Treatment
---@param part BodyPartTypeId
local function finish(job, part)
  local healer, patient, opts = job.healer, job.patient, job.options
  local power = powers(opts, healer:get_skill_level(firstaid))
  local amount = part:str() == "head" and power.head or part:str() == "torso" and power.torso or power.limbs
  local limb = part:int_id()
  if patient:get_part_hp_cur(limb) >= 1 then
    if amount > 0 then patient:heal(limb, amount)
    elseif amount < 0 then patient:apply_damage(nil, limb, -amount, false) end
  end
  local practice = float(opts.limb_power * 3)
  local you = gapi.get_avatar()
  local visible = healer:is_avatar() or patient:is_avatar() or you:sees(healer) or you:sees(patient)
  local own = healer:is_avatar() and patient:is_avatar()
  ---@param kind MsgType
  ---@param text string
  local function tell(kind, text)
    if visible then gapi.add_msg(kind, text) end
  end
  if patient:has_effect(bleeding, part) then
    if gapi.x_in_y(opts.bleed, 1) then
      patient:remove_effect(bleeding, part)
      tell(MsgType.good, own and locale.gettext("You stop the bleeding.") or locale.gettext("The bleeding is stopped."))
    else
      tell(MsgType.warning, own and locale.gettext("You fail to stop the bleeding.") or locale.gettext("The wound still bleeds."))
    end
    practice = float(practice + float(opts.bleed * 3))
  end
  if patient:has_effect(bitten, part) then
    if gapi.x_in_y(opts.bite, 1) then
      patient:remove_effect(bitten, part)
      tell(MsgType.good, own and locale.gettext("You clean the wound.") or locale.gettext("The wound is cleaned."))
    else
      tell(MsgType.warning, own and locale.gettext("Your wound still aches.") or locale.gettext("The wound still looks bad."))
    end
    practice = float(practice + float(opts.bite * 3))
  end
  if patient:has_effect(infected, part) then
    if gapi.x_in_y(opts.infect, 1) then
      local duration = patient:get_effect_dur(infected, part)
      patient:remove_effect(infected, part)
      patient:add_effect(recover, duration)
      tell(MsgType.good, own and locale.gettext("You disinfect the wound.") or locale.gettext("The wound is disinfected."))
    else
      tell(MsgType.warning, own and locale.gettext("Your wound still hurts.") or locale.gettext("The wound still looks nasty."))
    end
    practice = float(practice + float(opts.infect * 10))
  end
  if opts.long_action then
    healer:tell({ text = fill(locale.gettext("You finish using the %s."), job.item:full_name()) })
  end
  patient:take_effects(opts.effects)
  local left = opts.used_up_item
  if left and left.id ~= "" then
    local sample = gapi.create_old_item({ type = ItypeId.new(left.id), age = job.item:age() })
    sample.charges = left.charges
    for _, flag in ipairs(left.flags) do sample:set_flag(JsonFlagId.new(flag)) end
    for _ = 1, left.quantity do healer:i_add_or_drop(sample:copy()) end
  end
  ---@param id EffectTypeId
  ---@param quality integer
  local function dress(id, quality)
    patient:add_effect(id, one_turn, part)
    local effect = patient:get_effect(id, part)
    effect:set_duration(effect:get_int_dur_factor() * quality, false)
    practice = float(practice + 3 * quality)
  end
  if opts.bandages_power > 0 then
    dress(bandaged, power.bandage)
    patient:bandage_part(part)
  end
  if opts.disinfectant_power > 0 then
    dress(disinfected, power.disinfect)
    patient:disinfect_part(part)
  end
  healer:practice(firstaid, math.max(9, trunc(practice)), 99, false)
end

---Treat an immediate wound with explicit powers, as for cauterization.
---@param opts { item: Item, patient: Character?, force: boolean?, limb_power: number?, head_power: number?, torso_power: number?, bleed: number?, bite: number?, infect: number?, move_cost: integer? }
---@return BodyPartTypeId?
function Character:treat_wound(opts)
  local job = {
    healer = self, patient = opts.patient or self, item = opts.item, force = opts.force,
    options = load({
      move_cost = opts.move_cost or 100, limb_power = opts.limb_power or 0, limb_scaling = 0,
      head_power = opts.head_power or 0, torso_power = opts.torso_power or 0,
      bleed = opts.bleed, bite = opts.bite, infect = opts.infect,
    }),
  }
  local part = choose(job)
  if part then finish(job, part) end
  return part
end

---Finish first aid using the medicine still inside the original holder.
---@param opts { item: Item, part: BodyPartTypeId }
function Character:treat_part(opts)
  local medicine = opts.item:find_usable("heal")
  local options = medicine and medicine:get_type():obj():get_use_options("heal")
  if not medicine or not options then return false end
  finish({ healer = self, patient = self, item = medicine, options = options --[[@as HealingOptions]] }, opts.part)
  self:consume_charges(opts.item, medicine:charges_per_use())
  return true
end

---@param params ItemUseParams
local function use(params)
  local healer, item = params.user, params.item
  local opts = params.options --[[@as HealingOptions]]
  if healer:is_kept_by_diving() then return 0 end
  if healer:is_mounted() then
    healer:tell({ kind = MsgType.info, text = locale.gettext("You can't do that while mounted.") })
    return 0
  end
  local pos = params.pos
  local patient = healer:get_pos_ms() == pos and healer or gapi.get_character_at(pos)
  if not patient then
    gapi.add_msg(MsgType.debug, ("No heal target at position %d,%d,%d"):format(pos.x, pos.y, pos.z))
    patient = healer
  end
  local job = { healer = healer, patient = patient, item = item, options = opts }
  local part = choose(job)
  if not part then return 0 end
  local deferred = opts.long_action and healer:is_avatar() and patient:is_avatar()
  if not deferred or healer:has_activity(activity) then finish(job, part) end
  local cost = opts.move_cost
  if opts.long_action then cost = trunc(cost / math.min(10, healer:get_skill_level(firstaid) + 1)) end
  if deferred then
    healer:assign_activity(activity, cost, 0, 0, item:full_name())
    local act = healer:get_activity()
    act:add_targets({ item })
    act:add_str_value(part:str())
    healer:set_moves(0)
    return 0
  end
  healer:mod_moves(-cost)
  healer:tell({ kind = MsgType.good, text = fill(locale.gettext("You use your %s."), item:full_name()) })
  return item:charges_per_use()
end

---@param params ItemInfoParams
---@return ItemInfoLine[]
local function info(params)
  local opts = params.options --[[@as HealingOptions]]
  local power = powers(opts, gapi.get_avatar():get_skill_level(firstaid))
  local lines = {} ---@type ItemInfoLine[]
  ---@param text string
  ---@param value? number|string
  local function line(text, value)
    table.insert(lines, { category = "HEAL", text = text, value = type(value) == "number" and value or nil,
      format = type(value) == "string" and value or nil })
  end
  local hp = opts.head_power > 0 or opts.torso_power > 0 or opts.limb_power > 0
  local cure = opts.bleed > 0 or opts.bite > 0 or opts.infect > 0
  if hp or cure or opts.bandages_power > 0 or opts.disinfectant_power > 0 then
    line(locale.gettext("<bold>Healing effects</bold> "))
  end
  if hp then
    ---@param category string
    ---@param values { head: number, torso: number, limbs: number }
    local function row(category, values)
      table.insert(lines, { category = category, text = locale.gettext("Head: "), value = values.head, newline = false })
      table.insert(lines, { category = category, text = locale.gettext("  Torso: "), value = values.torso, newline = false })
      table.insert(lines, { category = category, text = locale.gettext("  Limbs: "), value = values.limbs })
    end
    line(locale.gettext("Base healing: "))
    row("HEAL_BASE", { head = opts.head_power, torso = opts.torso_power, limbs = opts.limb_power })
    line(locale.gettext("Actual healing: "))
    row("HEAL_ACT", power)
  end
  if opts.bandages_power > 0 then
    line(locale.gettext("Base bandaging quality: "), Character.healing_quality({ power = trunc(opts.bandages_power), base = true }))
    line(locale.gettext("Actual bandaging quality: "), Character.healing_quality({ power = power.bandage, base = false }))
  end
  if opts.disinfectant_power > 0 then
    line(locale.gettext("Base disinfecting quality: "), Character.healing_quality({ power = trunc(opts.disinfectant_power), base = true }))
    line(locale.gettext("Actual disinfecting quality: "), Character.healing_quality({ power = power.disinfect, base = false }))
  end
  if cure then
    line(locale.gettext("Chance to heal (percent): "))
    if opts.bleed > 0 then line(locale.gettext("* Bleeding: "), trunc(float(opts.bleed * 100))) end
    if opts.bite > 0 then line(locale.gettext("* Bite: "), trunc(float(opts.bite * 100))) end
    if opts.infect > 0 then line(locale.gettext("* Infection: "), trunc(float(opts.infect * 100))) end
  end
  line(locale.gettext("Moves to use: "), opts.move_cost)
  return lines
end

---@type IuseFunctionTable
local heal = { read = load, use = use, on_tick = use, info = info }
return { heal = heal }
