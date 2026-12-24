-- Examine action of the Autodoc, on its own or in a vehicle.

local common = require("lua/examine_common")
local fill = common.fill

local activity_operation = ActivityTypeId.new("ACT_OPERATION")
local effect_antibiotics = {
  EffectTypeId.new("strong_antibiotic"),
  EffectTypeId.new("antibiotic"),
  EffectTypeId.new("weak_antibiotic"),
}
local effect_bite = EffectTypeId.new("bite")
local effect_bleed = EffectTypeId.new("bleed")
local effect_disinfected = EffectTypeId.new("disinfected")
local effect_infected = EffectTypeId.new("infected")
local effect_pblue = EffectTypeId.new("pblue")
local effect_sleep = EffectTypeId.new("sleep")
local flag_in_cbm = JsonFlagId.new("IN_CBM")
local flag_no_packed = JsonFlagId.new("NO_PACKED")
local flag_no_sterile = JsonFlagId.new("NO_STERILE")
local flag_radioactive = JsonFlagId.new("RADIOACTIVE")
local flag_splint = JsonFlagId.new("SPLINT")
local item_arm_splint = ItypeId.new("arm_splint")
local item_leg_splint = ItypeId.new("leg_splint")
local item_broken_cyborg = ItypeId.new("bot_broken_cyborg")
local item_prototype_cyborg = ItypeId.new("bot_prototype_cyborg")
local item_corpse = ItypeId.new("corpse")
local surgery_skills = { SkillId.new("firstaid"), SkillId.new("computer"), SkillId.new("electronics") }

local moves_per_treatment = 500
local moves_to_set_up = 6000
local work_per_difficulty = TimeDuration.from_minutes(20)
local program_skill = 10
-- As if disinfected with a power of 4 by someone with first aid 10.
local disinfectant_intensity = 14

local couch_flag = "AUTODOC_COUCH"

---Shows a popup about the patient, whom the texts call `you` or `<npcname>`.
---@param texts { you: string, them: string }
function Character:popup_about(texts)
  if self:is_avatar() then return gapi.popup(texts.you) end
  local name = self:disp_name(false, false)
  gapi.popup((texts.them:gsub("<npcname>", function() return name end)))
end

---@return Npc[]
local allies = function()
  local avatar, found = gapi.get_avatar(), {}
  for _, npc in ipairs(gapi.get_all_npcs()) do
    if not npc:is_hallucination() and npc:is_ally(avatar) then table.insert(found, npc) end
  end
  return found
end

---The user or an ally on this tile.
---@param tile TripointBubMs
---@return Character?
function Character:find_helper_at(tile)
  if self:get_pos_ms() == tile then return self end
  for _, npc in ipairs(allies()) do
    if npc:get_pos_ms() == tile then return npc end
  end
end

---@param tile TripointBubMs
---@return boolean
function Map:is_couch_at(tile)
  return self:has_furn_flag_at(couch_flag, tile) or self:has_vehicle_part_with_feature_at(tile, couch_flag)
end

---The couch next to the Autodoc with someone on it, or else any couch.
---@param pos TripointBubMs
---@return TripointBubMs? couch
---@return Character? patient
function Character:find_couch(pos)
  local map = gapi.get_map()
  local couch
  for _, tile in ipairs(map:points_in_radius(pos, 1)) do
    -- A ramp continues a floor above or below.
    local rise = map:has_flag_at("RAMP_UP", tile) and 1 or map:has_flag_at("RAMP_DOWN", tile) and -1 or 0
    local place = tile + TripointRelMs.new(0, 0, rise)
    if map:is_couch_at(place) then
      couch = place
      local patient = self:find_helper_at(place)
      if patient then return couch, patient end
    end
  end
  return couch, nil
end

---@param pos TripointBubMs
---@return boolean
function Character:has_operator_at(pos)
  local map = gapi.get_map()
  for _, tile in ipairs(map:points_in_radius(pos, 1)) do
    if not map:is_couch_at(tile) and self:find_helper_at(tile) then return true end
  end
  return false
end

---Everything on a tile and in the vehicle part with this feature there.
---@param pos TripointBubMs
---@param feature string
---@return Item[]
local items_at = function(pos, feature)
  local map = gapi.get_map()
  local found = {}
  for _, items in ipairs({ map:get_items_at(pos):items(), map:get_vehicle_items_at(pos, feature) }) do
    for _, item in ipairs(items) do
      table.insert(found, item)
    end
  end
  return found
end

---@param couch TripointBubMs
---@return Item?
local cyborg_on = function(couch)
  for _, item in ipairs(items_at(couch, couch_flag)) do
    local id = item:get_type()
    if id == item_broken_cyborg or id == item_prototype_cyborg then return item end
    if id == item_corpse then
      local kind = item:get_mtype():str()
      if kind == "mon_broken_cyborg" or kind == "mon_prototype_cyborg" then return item end
    end
  end
end

---@param couch TripointBubMs
function Character:treat_cyborg(couch)
  local cyborg = cyborg_on(couch)
  if not cyborg then
    gapi.popup(
      locale.gettext("No patient found located on the connected couches.  Operation impossible.  Exiting.")
    )
    return
  end
  if cyborg:get_type() == item_corpse and not cyborg:is_active() then
    return gapi.popup(locale.gettext("Patient is dead.  Please remove corpse to proceed.  Exiting."))
  elseif cyborg:get_type() ~= item_prototype_cyborg then
    gapi.popup(
      locale.gettext(
        "ERROR Bionic Level Assessement: FULL CYBORG.  Autodoc Mk. XI can't opperate.  Please move patient to appropriate facility.  Exiting."
      )
    )
    return
  end
  local menu = UiList.new()
  menu:text(locale.gettext("Autodoc Mk. XI.  Status: Online.  Please choose operation."))
  menu:add_entry({ id = 1, key = "i", text = locale.gettext("Choose Compact Bionic Module to install.") })
  menu:add_entry({ id = 2, key = "u", text = locale.gettext("Choose installed bionic to uninstall.") })
  local choice = menu:query()
  if choice == 1 then
    gapi.popup(locale.gettext("ERROR NO SPACE AVAILABLE.  Operation impossible.  Exiting."))
  elseif choice == 2 then
    local bionics = UiList.new()
    bionics:text(locale.gettext("Choose bionic to uninstall"))
    bionics:add(0, locale.gettext("Personality_Override"))
    for index = 1, 6 do
      bionics:add(index, locale.gettext("C0RR#PTED?D#TA"))
    end
    if bionics:query() == 0 then
      gapi.rescue_cyborg({ item = cyborg, pos = couch, installer = self })
    else
      gapi.popup(locale.gettext("UNKNOWN COMMAND.  Autodoc Mk. XI. Crashed."))
    end
  end
end

---The user, or an ally who is better at this. Nil if the player gives up because that ally sleeps.
---@param difficulty integer
---@return Character?
function Character:find_best_installer(difficulty)
  local own_skill = self:bionics_skill(surgery_skills)
  local own_chance = gapi.bionic_success_chance(own_skill, difficulty)
  local better = {}
  for index, ally in ipairs(allies()) do
    local skill = ally:bionics_skill(surgery_skills)
    if skill > own_skill then table.insert(better, { who = ally, skill = skill, index = index }) end
  end
  table.sort(better, function(a, b) return a.skill > b.skill or (a.skill == b.skill and a.index < b.index) end)
  for _, ally in ipairs(better) do
    local name = ally.who:disp_name(false, false)
    local chance = gapi.bionic_success_chance(ally.skill, difficulty)
    if not ally.who:has_effect(effect_sleep) then
      --~ %1$s is the name of the ally
      local text = locale.gettext("%1$s will perform the operation with a %2$d chance of success.")
      gapi.add_msg(fill(text, name, chance))
      return ally.who
    end
    --~ %1$s is the name of the ally
    local text = locale.gettext(
      "<color_white>%1$s is asleep, but has a <color_green>%2$d<color_white> chance of success compared to your <color_red>%3$d<color_white> chance of success.  Continue with a higher risk of failure?</color>"
    )
    if not gapi.query_yn(fill(text, name, chance, own_chance)) then return nil end
  end
  return self
end

---@param patient Character
function Character:install_bionic_in(patient)
  local item = self:choose_bionic({ patient = patient })
  if not item then return end
  local id = item:get_type()
  local bionic = id:obj():slot_bionic()
  local difficulty = bionic.difficulty
  local installer = self:find_best_installer(difficulty)
  if not installer then return end

  local program = bionic.installation_data
  local has_program = #self:crafting_inventory():items_with(function(it) return it:get_type() == program end) > 0
  local skill = has_program and program_skill or -1
  if not patient:operate({ install = id, installer = installer, skill = skill, check = true }) then return end

  local needed = patient:needs_anesthesia()
  local duration = gapi.activity_time(work_per_difficulty * difficulty)
  patient:anesthetize({ duration = duration, installer = installer, needed = needed })
  if needed then self:use_requirement(assert(requirements.get("anesthetic")) * (difficulty * 14)) end
  item:detach()
  self:invalidate_crafting_inventory()
  installer:mod_moves(-moves_to_set_up)
  patient:operate({ install = id, installer = installer, skill = skill })
  if has_program then patient:consume_item(program, 1) end
end

---Lets the player choose one of the bionics of the patient, shown as items that the avatar has for as long.
---@param patient Character
---@return ItypeId?
function Character:choose_bionic_of(patient)
  local avatar = gapi.get_avatar()
  for _, bionic in ipairs(patient:get_bionics()) do
    local id = ItypeId.new(bionic:str())
    if id:is_valid() then
      local shown = gapi.create_item(id, -1)
      shown:set_flag(flag_in_cbm)
      shown:set_flag(flag_no_sterile)
      shown:set_flag(flag_no_packed)
      avatar:add_item(shown)
    end
  end
  local item = self:choose_bionic({ patient = patient, remove = true })
  local id = item and item:get_type()
  avatar:remove_items_if({ flags = flag_in_cbm })
  return id
end

---Kinds of tools at hand that have anesthetics left.
---@return ItypeId[]
function Character:find_anesthesia_tools()
  local found = {}
  for _, item in ipairs(self:crafting_inventory():items_with(function(it) return it:get_quality("ANESTHESIA") > 0 end)) do
    if item:ammo_remaining() >= 1 then table.insert(found, item:get_type()) end
  end
  return found
end

---@param patient Character
function Character:uninstall_bionic_of(patient)
  local needed = patient:needs_anesthesia()
  local tools = needed and self:find_anesthesia_tools() or {}
  if not patient:has_bionics() then
    return patient:popup_about({
      you = locale.gettext("You don't have any bionics installed."),
      them = locale.gettext("<npcname> doesn't have any bionics installed."),
    })
  end
  local item_id = self:choose_bionic_of(patient)
  if not item_id then return end
  local bionic = item_id:obj():slot_bionic()
  local id, difficulty = bionic.bionic_id, bionic.difficulty
  local installer = self:find_best_installer(difficulty)
  if not installer or not patient:operate({ remove = id, installer = installer, check = true }) then return end

  local duration = gapi.activity_time(work_per_difficulty * difficulty)
  patient:anesthetize({ duration = duration, installer = installer, needed = needed })
  -- 2 ml a minute.
  if needed then self:use_any_tool(tools, difficulty * 40) end
  installer:mod_moves(-moves_to_set_up)
  patient:operate({ remove = id, installer = installer })
end

---@class LimbSplint
---@field id ItypeId
---@field missing string

---@param autodoc { pos: TripointBubMs, stock: table<string, integer?> } How many splints of each type it has.
function Character:splint_limbs(autodoc)
  local stock = autodoc.stock
  local arm, leg = stock[item_arm_splint:str()], stock[item_leg_splint:str()]
  if arm == 0 and leg == 0 then
    return gapi.popup(
      locale.gettext("Internal supply of splints exhausted.  Operation impossible.  Exiting.")
    )
  end
  local no_arm =
    locale.gettext("Internal supply of arm splints exhausted.  Splinting broken arms impossible.  Exiting.")
  local no_leg =
    locale.gettext("Internal supply of leg splints exhausted.  Splinting broken legs impossible.  Exiting.")
  ---@type table<string, LimbSplint?>
  local splints = {
    arm_l = { id = item_arm_splint, missing = no_arm },
    arm_r = { id = item_arm_splint, missing = no_arm },
    leg_l = { id = item_leg_splint, missing = no_leg },
    leg_r = { id = item_leg_splint, missing = no_leg },
  }
  local found = false
  for _, part in ipairs(self:get_all_body_parts(true)) do
    if self:is_limb_broken(part) then
      found = true
      self:mod_moves(-moves_per_treatment)
      local splint = splints[part:str_id():str()]
      if splint and stock[splint.id:str()] == 0 then
        gapi.popup(splint.missing)
      else
        if splint then
          local taken = gapi.get_map():take_items({ pos = autodoc.pos, radius = 1, type = splint.id, count = 1 })
          for _, item in ipairs(taken) do
            self:wear_detached(item, false)
          end
        end
        if self:worn_with_flag(flag_splint, part) then
          local name = gapi.body_part_name(part)
          self:add_msg_player_or_npc(
            MsgType.good,
            string.format(locale.gettext("The machine rapidly sets and splints your broken %s."), name),
            string.format(locale.gettext("The machine rapidly sets and splints <npcname>'s broken %s."), name)
          )
          local missing = self:get_part_hp_max(part) // 2 - self:get_part_hp_cur(part)
          if missing > 0 then self:heal(part, missing) end
        end
      end
    end
  end
  if not found then
    self:popup_about({
      you = locale.gettext("You have no limbs that require splinting."),
      them = locale.gettext("<npcname> doesn't have limbs that require splinting."),
    })
  end
end

function Character:treat_infection()
  if not self:has_effect(effect_infected) then return end
  for _, antibiotic in ipairs(effect_antibiotics) do
    if self:has_effect(antibiotic) then
      self:add_msg_player_or_npc(
        MsgType.info,
        locale.gettext(
          "The autodoc detected a bacterial infection in your body, but as it also detected you've already taken antibiotics, it decided not to apply another dose right now."
        ),
        locale.gettext(
          "The autodoc detected a bacterial infection in <npcname>'s body, but as it also detected they've already taken antibiotics, it decided not to apply another dose right now."
        )
      )
      return
    end
  end
  self:add_effect(effect_antibiotics[1], TimeDuration.from_hours(12))
  self:mod_pain(3)
  self:add_msg_player_or_npc(
    MsgType.good,
    locale.gettext("The autodoc detected a bacterial infection in your body and injected antibiotics to treat it."),
    locale.gettext(
      "The autodoc detected a bacterial infection in <npcname>'s body and injected antibiotics to treat it."
    )
  )
end

---@param patient Character
function Character:treat_wounds_of(patient)
  if
    not patient:has_effect(effect_bleed)
    and not patient:has_effect(effect_infected)
    and not patient:has_effect(effect_bite)
  then
    self:add_msg_player_or_npc(
      MsgType.info,
      locale.gettext("You don't have any wounds that need treatment."),
      locale.gettext("<npcname> doesn't have any wounds that need treatment.")
    )
    return
  end
  patient:treat_infection()
  for _, limb in ipairs(patient:get_all_body_parts(true)) do
    local part, name = limb:str_id(), gapi.body_part_name(limb)
    if patient:has_effect(effect_bleed, part) then
      patient:remove_effect(effect_bleed, part)
      local you =
        locale.gettext("The autodoc detected a bleeding on your %s and applied a hemostatic drug to stop it.")
      local them =
        locale.gettext("The autodoc detected a bleeding on <npcname>'s %s and applied a hemostatic drug to stop it.")
      patient:add_msg_player_or_npc(MsgType.good, string.format(you, name), string.format(them, name))
    end
    if patient:has_effect(effect_bite, part) then
      patient:remove_effect(effect_bite, part)
      local you = locale.gettext("The autodoc detected an open wound on your %s and applied a disinfectant to clean it.")
      local them =
        locale.gettext("The autodoc detected an open wound on <npcname>'s %s and applied a disinfectant to clean it.")
      patient:add_msg_player_or_npc(MsgType.good, string.format(you, name), string.format(them, name))
      patient:add_effect(effect_disinfected, TimeDuration.from_turns(1), part)
      local disinfected = patient:get_effect(effect_disinfected, part)
      disinfected:set_duration(disinfected:get_int_dur_factor() * disinfectant_intensity, false)
      patient:disinfect_part(part)
    end
  end
  patient:mod_moves(-moves_per_treatment)
end

function Character:treat_radiation()
  self:mod_moves(-moves_per_treatment)
  local level = self:get_rad()
  self:add_msg_player_or_npc(
    MsgType.info,
    string.format(locale.gettext("The autodoc scanned you and detected a radiation level of %d mSv."), level),
    string.format(locale.gettext("The autodoc scanned <npcname> and detected a radiation level of %d mSv."), level)
  )
  if level ~= 0 and self:has_effect(effect_pblue) then
    self:add_msg_player_or_npc(
      MsgType.info,
      locale.gettext(
        "The autodoc detected an anti-radiation drug in your bloodstream, so it decided not to administer another dose right now."
      ),
      locale.gettext(
        "The autodoc detected an anti-radiation drug in <npcname>'s bloodstream, so it decided not to administer another dose right now."
      )
    )
  elseif level ~= 0 then
    gapi.add_msg(
      MsgType.good,
      locale.gettext("The autodoc administered an anti-radiation drug to treat radiation poisoning.")
    )
    self:mod_pain(3)
    self:add_effect(effect_pblue, TimeDuration.from_hours(1))
  end
  local leak = self:leak_level(flag_radioactive)
  if leak ~= 0 then
    local text = locale.gettext(
      "Warning!  Autodoc detected a radiation leak of %d mSv from items in patient's possession.  Urgent decontamination procedures highly recommended."
    )
    gapi.popup(string.format(text, leak))
  end
end

function Character:analyze_blood()
  self:mod_moves(-moves_per_treatment)
  self:conduct_blood_analysis()
  self:add_msg_player_or_npc(
    MsgType.info,
    locale.gettext("The autodoc analyzed your blood."),
    locale.gettext("The autodoc analyzed <npcname>'s blood.")
  )
end

---@return string
local operator_warning = function()
  local sign = "<color_yellow> /</color><color_red>!</color><color_yellow>\\</color>"
  return sign
    .. "<color_red>"
    .. locale.gettext(" WARNING: Operator missing")
    .. "</color>"
    .. sign
    .. locale.gettext(
      "\n Using the Autodoc without an operator can lead to <color_light_cyan>serious injuries</color> and <color_light_cyan>various internal bionic malfunctions</color>.\n Manufacturer <color_light_green>guarantees automated bionic installation in functional condition</color>.\n Manufacturer <color_light_cyan>does not guarantee automated bionic uninstallation</color>.\n By continuing with the operation you accept the risks and acknowledge that you will not take any legal actions against this facility in case of an accident.\n\nThe following skills affect autodoc installation: Computers, First Aid, and Electronics."
    )
end

local examine = {}

---@param params ExamineParams
examine.autodoc = function(params)
  local user, pos = params.user, params.pos
  local couch, patient = user:find_couch(pos)
  if not couch then
    return gapi.popup(locale.gettext("No connected couches found.  Operation impossible.  Exiting."))
  end
  if not patient then return user:treat_cyborg(couch) end
  if patient:has_activity(activity_operation) then
    local text = locale.gettext(
      "Operation underway.  Please wait until the end of the current procedure.  Estimated time remaining: %s."
    )
    local work_left = TimeDuration.from_turns(math.ceil(patient:get_activity().moves_left / 100))
    gapi.popup(string.format(text, tostring(gapi.activity_time(work_left))))
    local working = locale.gettext("The autodoc is working on %s.")
    if user:is_avatar() then
      gapi.add_msg(MsgType.info, string.format(working, patient:disp_name(false, false)))
    end
    return
  end

  ---@type table<string, integer?>
  local stock = { [item_arm_splint:str()] = 0, [item_leg_splint:str()] = 0 }
  for _, item in ipairs(items_at(pos, "AUTODOC")) do
    local id = item:get_type():str()
    local count = stock[id]
    if count then stock[id] = count + 1 end
  end
  local header = user:has_operator_at(pos)
      and locale.gettext("Autodoc Mk. XI.  Status: Online.  Please choose operation")
    or operator_warning()
  local supplies = locale.gettext(
    "\n\n<color_white>Internal supplies:</color>\n Arm splints: %d\n Leg splints: %d"
  )
  local menu = UiList.new()
  menu:text(header .. string.format(supplies, stock[item_arm_splint:str()], stock[item_leg_splint:str()]))
  menu:add_entry({ id = 0, key = "i", text = locale.gettext("Choose Compact Bionic Module to install") })
  menu:add_entry({ id = 1, key = "u", text = locale.gettext("Choose installed bionic to uninstall") })
  menu:add_entry({ id = 2, key = "s", text = locale.gettext("Splint broken limbs") })
  menu:add_entry({ id = 3, key = "w", text = locale.gettext("Treat wounds") })
  menu:add_entry({ id = 4, key = "r", text = locale.gettext("Check radiation level") })
  menu:add_entry({ id = 5, key = "b", text = locale.gettext("Conduct blood analysis") })
  local choice = menu:query()
  if choice == 0 then
    user:install_bionic_in(patient)
  elseif choice == 1 then
    user:uninstall_bionic_of(patient)
  elseif choice == 2 then
    patient:splint_limbs({ pos = pos, stock = stock })
  elseif choice == 3 then
    user:treat_wounds_of(patient)
  elseif choice == 4 then
    patient:treat_radiation()
  elseif choice == 5 then
    patient:analyze_blood()
  end
end

return examine
