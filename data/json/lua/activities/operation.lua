-- The surgery that puts a bionic in or takes it out, by an autodoc or by a person.
--
-- `values` holds the difficulty, the margin of the roll (0 or less for a failure), the power that the
-- bionic adds, the skill of the surgeon, and 1 once the bionic has been put in or taken out.
-- `str_values` holds "install" or "uninstall", the bionic, the name of the surgeon, and "true" if an
-- autodoc does the work.


local common = require("lua/activities/common")

local bionic_painkiller = BionicDataId.new("bio_painkiller")
local effect_bleed = EffectTypeId.new("bleed")
local effect_blind = EffectTypeId.new("blind")
local effect_narcosis = EffectTypeId.new("narcosis")
local effect_sleep = EffectTypeId.new("sleep")
local effect_under_operation = EffectTypeId.new("under_operation")
local part_eyes = "eyes"
local part_torso = BodyPartTypeId.new("torso")
local trait_no_pain = MutationBranchId.new("NOPAIN")

---@class Operation
---@field user Character
---@field activity PlayerActivity
---@field bionic BionicDataId
---@field difficulty integer
---@field success integer
---@field skill integer
---@field attempted boolean
---@field installs boolean
---@field autodoc boolean
---@field surgeon string

---@param params LuaActivityCallbackParams
---@return Operation
local read_operation = function(params)
  local values = params.activity.values
  local texts = params.activity.str_values
  return {
    user = params.user,
    activity = params.activity,
    bionic = BionicDataId.new(assert(texts[2])),
    difficulty = assert(values[1]),
    success = assert(values[2]),
    skill = assert(values[4]),
    attempted = (values[5] or 0) ~= 0,
    installs = texts[1] ~= "uninstall",
    autodoc = texts[4] == "true",
    surgeon = texts[3] or "",
  }
end

---Whether the avatar sees the operation. A patient under narcosis sees it only without feeling pain.
---@return boolean
function Character:is_operation_seen()
  local avatar = gapi.get_avatar()
  return avatar:sees(self:get_pos_ms())
    and (
      not avatar:has_effect(effect_narcosis)
      or avatar:has_bionic(bionic_painkiller)
      or avatar:has_trait(trait_no_pain)
    )
end

---Tells the avatar what happens to the patient, for each body part that the bionic takes room in.
---@param texts { operation: Operation, type: MsgType, you: string, npc: string, parts: BodyPartTypeId[]? }
local tell_patient = function(texts)
  local operation = texts.operation
  if not texts.parts then
    operation.user:add_msg_player_or_npc(texts.type, texts.you, texts.npc)
    return
  end
  for _, part in ipairs(texts.parts) do
    local name = part:accusative_name()
    operation.user:add_msg_player_or_npc(texts.type, string.format(texts.you, name), string.format(texts.npc, name))
  end
end

---The patient left the couch or the autodoc broke down.
---@param operation Operation
---@param parts BodyPartTypeId[]
local fail_catastrophically = function(operation, parts)
  local user = operation.user
  local seen = user:is_operation_seen()
  user:remove_effect(effect_under_operation)
  operation.activity:set_to_null()
  if seen then
    gapi.add_msg(MsgType.bad, locale.gettext("The autodoc suffers a catastrophic failure."))
    tell_patient({
      operation = operation,
      type = MsgType.bad,
      you = locale.gettext("The Autodoc's failure damages you greatly."),
      npc = locale.gettext("The Autodoc's failure damages <npcname> greatly."),
    })
  end

  local hour = TimeDuration.from_hours(1)
  local damage = 20 * operation.difficulty
  if #parts == 0 then
    user:add_effect(effect_bleed, hour, nil, operation.difficulty)
    user:apply_damage(nil, part_torso:int_id(), damage, false)
    return
  end
  for _, part in ipairs(parts) do
    user:add_effect(effect_bleed, hour, part, operation.difficulty)
    user:apply_damage(nil, part:int_id(), damage, false)
    if seen then
      tell_patient({
        operation = operation,
        type = MsgType.bad,
        you = locale.gettext("Your %s is ripped open."),
        npc = locale.gettext("<npcname>'s %s is ripped open."),
        parts = { part },
      })
    end
    if part:str() == part_eyes then user:add_effect(effect_blind, hour) end
  end
end

---Puts the bionic in or takes it out.
---@param operation Operation
---@param seen boolean
local attempt = function(operation, seen)
  local user = operation.user
  local activity = operation.activity
  local values = common.copy_values(activity)
  values[5] = 1
  activity.values = values

  if seen and operation.autodoc then
    gapi.add_msg(
      MsgType.info,
      operation.installs and locale.gettext("The Autodoc attempts to carefully insert the bionic.")
        or locale.gettext("The Autodoc attempts to carefully extract the bionic.")
    )
  end

  local bionic = operation.bionic
  local possible = user:has_bionic(bionic)
  if operation.installs then possible = bionic:is_valid() end
  if not possible then
    gdebug.log_error(
      string.format(
        operation.installs and "%s is not a valid bionic" or "Tried to uninstall %s, but it is not installed",
        bionic:str()
      )
    )
    user:remove_effect(effect_under_operation)
    activity:set_to_null()
    return
  end

  if operation.installs then
    user:finish_bionic_install({
      bionic = bionic,
      difficulty = operation.difficulty,
      success = operation.success,
      skill = operation.skill,
      installer = operation.surgeon,
    })
  else
    user:finish_bionic_removal({
      bionic = bionic,
      difficulty = operation.difficulty,
      success = operation.success,
      skill = operation.skill,
    })
  end
end

---@param operation Operation
---@param parts BodyPartTypeId[]
local report_cutting = function(operation, parts)
  if #parts == 0 then
    tell_patient({
      operation = operation,
      type = MsgType.info,
      you = locale.gettext("The Autodoc is meticulously cutting you open."),
      npc = locale.gettext("The Autodoc is meticulously cutting <npcname> open."),
    })
  elseif operation.autodoc then
    tell_patient({
      operation = operation,
      type = MsgType.info,
      you = locale.gettext("The Autodoc is meticulously cutting your %s open."),
      npc = locale.gettext("The Autodoc is meticulously cutting <npcname>'s %s open."),
      parts = parts,
    })
  end
end

---@param operation Operation
---@param parts BodyPartTypeId[]
local report_stitching = function(operation, parts)
  if not operation.autodoc then return end
  if operation.success <= 0 then
    tell_patient({
      operation = operation,
      type = MsgType.bad,
      you = locale.gettext(
        "The Autodoc is moving erratically through the rest of its program, not actually stitching your wounds."
      ),
      npc = locale.gettext(
        "The Autodoc is moving erratically through the rest of its program, not actually stitching <npcname>'s wounds."
      ),
    })
  elseif #parts == 0 then
    tell_patient({
      operation = operation,
      type = MsgType.info,
      you = locale.gettext("The Autodoc is stitching you back up."),
      npc = locale.gettext("The Autodoc is stitching <npcname> back up."),
    })
  else
    tell_patient({
      operation = operation,
      type = MsgType.info,
      you = locale.gettext("The Autodoc is stitching your %s back up."),
      npc = locale.gettext("The Autodoc is stitching <npcname>'s %s back up."),
      parts = parts,
    })
  end
end

---Keeps the patient asleep until the operation ends.
---@param time_left TimeDuration
function Character:keep_asleep(time_left)
  local missing = time_left
  if self:has_effect(effect_narcosis) then
    missing = time_left - self:get_effect_dur(effect_narcosis)
    if missing:to_turns() < 0 then return end
  end
  self:add_effect(effect_narcosis, missing)
  self:add_effect(effect_sleep, missing)
end

---@param params LuaActivityCallbackParams
local turn = function(params)
  local operation = read_operation(params)
  local user = operation.user
  local map = gapi.get_map()
  local pos = user:get_pos_ms()
  local parts = operation.bionic:is_valid() and operation.bionic:obj():get_occupied_parts() or {}
  local seen = user:is_operation_seen()
  local time_left = operation.activity:time_left()

  if operation.autodoc and map:is_inbounds(pos) then
    local on_couch = map:find_flag_near({ pos = pos, flag = "AUTODOC_COUCH", radius = 0 })
    local autodoc = map:find_flag_near({ pos = pos, flag = "AUTODOC", radius = 1 })
    if not on_couch or not autodoc then fail_catastrophically(operation, parts) end
  end

  -- The first half opens the patient, the second closes them again.
  local half = TimeDuration.from_minutes(10 * operation.difficulty):to_turns() * 100
  local reports = seen and gapi.once_every(TimeDuration.from_minutes(2 * operation.difficulty))
  if operation.activity.moves_left > half then
    if reports then report_cutting(operation, parts) end
  elseif not operation.attempted then
    attempt(operation, seen)
  elseif reports then
    report_stitching(operation, parts)
  end

  user:keep_asleep(time_left)
end

---@class OperationResult
---@field type MsgType
---@field text string
---@field sound string?
---@field variant string?

---@param operation Operation
---@return OperationResult
local judge = function(operation)
  local succeeded = operation.success > 0
  if not operation.autodoc then
    if succeeded then return { type = MsgType.good, text = locale.gettext("The operation is a success.") } end
    if operation.installs then
      return {
        type = MsgType.warning,
        text = locale.gettext("Bionic was installed and activated but a complication happened during operation!"),
      }
    end
    return { type = MsgType.bad, text = locale.gettext("The operation is a failure.") }
  end
  if succeeded then
    return {
      type = MsgType.good,
      text = locale.gettext(
        "The Autodoc returns to its resting position after successfully performing the operation."
      ),
      sound = locale.gettext('a short upbeat jingle: "Operation successful"'),
      variant = "success",
    }
  end
  if operation.installs then
    return {
      type = MsgType.warning,
      text = locale.gettext(
        "The Autodoc completes installation and activates bionic but reports about complications during operation."
      ),
      sound = locale.gettext(
        'a sad beeping noise: "Complications detected!  Report to medical personnel immediately!"'
      ),
      variant = "failure",
    }
  end
  return {
    type = MsgType.bad,
    text = locale.gettext("The Autodoc jerks back to its resting position after failing the operation."),
    sound = locale.gettext('a sad beeping noise: "Operation failed"'),
    variant = "failure",
  }
end

---@param params LuaActivityCallbackParams
local finish = function(params)
  local operation = read_operation(params)
  local result = judge(operation)
  gapi.add_msg(result.type, result.text)
  if result.sound then
    local autodoc =
      gapi.get_map():find_flag_near({ pos = operation.user:get_pos_ms(), flag = "AUTODOC", radius = 1 })
    if autodoc then
      gapi.sound({
        pos = autodoc,
        volume = "60 dB",
        category = "music",
        text = result.sound,
        id = "Autodoc",
        variant = result.variant,
      })
    end
  end
  operation.user:remove_effect(effect_under_operation)
end

return { OPERATION_TURN = turn, OPERATION_FINISH = finish }
