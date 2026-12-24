-- Learning: reading a book, studying a spell, and listening to the trees.

local common = require("lua/activities/common")
local one_in = common.one_in

local morale_tree_communion = MoraleTypeDataId.new("morale_tree_communion")
local trait_spiritual = MutationBranchId.new("SPIRITUAL")

local turns_of_six_seconds = 6
-- Turns between two reports on what a spell study has taught so far.
local report_every = 600
-- Moves that keep the study going until the spell gains a level.
local moves_until_level = 1000000

---Uses the power of the device that shows a digital book. Returns false if there is no such device.
---@param user Character
---@param file Item
---@return boolean
local use_reader = function(user, file)
  local reader = user:get_reader_for(file)
  if not reader then return false end
  local minutes = common.truncate(reader:get_var_num("digital_read_charge_interval_minutes", 1))
  if gapi.once_every(TimeDuration.from_minutes(math.max(1, minutes))) then
    user:consume_charges(reader, reader:get_type():obj():charges_to_use())
  end
  return true
end

---@param params LuaActivityCallbackParams
local read_turn = function(params)
  local user = params.user
  local activity = params.activity
  local book = activity:get_target(1)
  if book and book:is_digital_file() and not use_reader(user, book) then
    user:add_msg({
      type = MsgType.bad,
      player = locale.gettext("Your reader is no longer available.  You stop studying."),
    })
    activity:set_to_null()
    return
  end

  if user:is_npc() then
    user:set_moves(0)
  elseif activity.str_values[1] == "martial_art" and one_in(3) then
    -- Training is tiring. The first of `values` keeps the stamina from recovering meanwhile.
    local values = common.copy_values(activity)
    user:set_stamina((values[1] or user:get_stamina()) - 1)
    values[1] = user:get_stamina()
    activity.values = values
  end

  -- The book may be gone by now, such as by its last use through the reader.
  if not gapi.once_every(TimeDuration.from_minutes(1)) then return end
  local held = activity:get_target(1)
  if not held or not held:is_book() then
    user:add_msg({ type = MsgType.bad, player = locale.gettext("You lost your book!  You stop reading.") })
    activity:set_to_null()
  end
end

---@param params LuaActivityCallbackParams
---@return boolean?
local read_finish = function(params)
  local book = params.activity:get_target(1)
  if not book then
    gdebug.log_error("reading: the book is gone")
    return
  end
  -- This ends the activity, or starts to read on.
  params.user:finish_reading(book)
  return true
end

---@class SpellStudy
---@field xp integer
---@field levels integer
---@field dark integer @-1 if there was too little light to go on
---@field turns integer
---@field reported integer @experience that the last report counted

---What the study has given so far, which `values` of the activity keeps.
---@param activity PlayerActivity
---@return SpellStudy
local read_study = function(activity)
  local values = activity.values
  return {
    xp = values[1] or 0,
    levels = values[2] or 0,
    dark = values[3] or 0,
    turns = values[4] or 0,
    reported = values[5] or 0,
  }
end

---Studies a spell that the user knows for a turn.
---@param params LuaActivityCallbackParams
---@param study SpellStudy
local study_known_spell = function(params, study)
  local user = params.user
  local activity = params.activity
  local spell = user:get_magic():get_spell(SpellTypeId.new(activity.name))
  local old_level = spell:get_level()
  local xp = common.roll_remainder(spell:exp_modifier(user) / turns_of_six_seconds)
  study.xp = study.xp + xp
  spell:gain_exp(xp)

  if study.turns % report_every == report_every - 1 then
    local text = locale.gettext("You gained %i experience in %s")
    user:add_msg({ type = MsgType.good, player = common.format(text, study.xp - study.reported, spell:name()) })
    study.reported = study.xp
  end

  local new_level = spell:get_level()
  local until_level = activity.str_values[1] == "gain_level"
  if new_level > old_level then
    study.levels = study.levels + new_level - old_level
    gapi.send_event("player_levels_spell", { spell = spell.id:str(), new_level = new_level })
    if until_level then activity.moves_left = 0 end
  elseif until_level then
    activity.moves_left = moves_until_level
  end
end

---@param params LuaActivityCallbackParams
local study_turn = function(params)
  local activity = params.activity
  local study = read_study(activity)
  if params.user:can_see_fine_details() then
    if activity.str_values[2] == "study" then study_known_spell(params, study) end
    study.turns = study.turns + 1
  else
    study.dark = -1
    activity.moves_left = 0
  end
  activity.values = { study.xp, study.levels, study.dark, study.turns, study.reported }
end

---@param params LuaActivityCallbackParams
local study_finish = function(params)
  local user = params.user
  local activity = params.activity
  local spell_id = SpellTypeId.new(activity.name)
  local mode = activity.str_values[2]
  local study = read_study(activity)
  activity:set_to_null()

  if mode == "study" then
    local levels = ""
    if study.levels > 0 then
      levels = string.format(locale.vgettext(" and %d level", " and %d levels", study.levels), study.levels)
    end
    local text = locale.gettext("You gained %i experience%s from your study session.")
    user:add_msg({ type = MsgType.good, player = common.format(text, study.xp, levels) })
    local spell = user:get_magic():get_spell(spell_id)
    user:practice(spell:get_skill(), study.xp, spell:get_difficulty(), false)
  elseif mode == "learn" and study.dark == 0 then
    user:get_magic():learn_spell(spell_id, user)
  end
  if study.dark == -1 then
    user:add_msg({ type = MsgType.bad, player = locale.gettext("It's too dark to read.") })
  end
end

---The first of `values` counts the turns until the roots have reached the trees.
---@param params LuaActivityCallbackParams
local commune_turn = function(params)
  local user = params.user
  local activity = params.activity
  local spiritual = user:has_trait(trait_spiritual)
  local values = common.copy_values(activity)
  local rooting = values[1] or 0
  if rooting > 0 then
    values[1] = rooting - 1
    activity.values = values
    if rooting == 1 then
      user:add_msg({
        type = MsgType.good,
        player = spiritual and locale.gettext("The ancient tree spirits answer your call.")
          or locale.gettext("Your communion with the trees has begun."),
      })
    end
    return
  end

  if not gapi.once_every(TimeDuration.from_minutes(1)) then return end
  if not user:reveal_woods(3) then
    user:add_msg({ type = MsgType.info, player = locale.gettext("The trees have shown you what they will.") })
    activity:set_to_null()
    return
  end
  local hours = TimeDuration.from_hours
  if spiritual then
    user:add_morale(morale_tree_communion, 2, 30, hours(8), hours(6), false)
  else
    user:add_morale(morale_tree_communion, 1, 15, hours(2), hours(1), false)
  end
  if one_in(128) then user:add_msg({ player = snippets.random("tree_communion") }) end
end

return {
  READ_TURN = read_turn,
  READ_FINISH = read_finish,
  STUDY_SPELL_TURN = study_turn,
  STUDY_SPELL_FINISH = study_finish,
  TREE_COMMUNION_TURN = commune_turn,
}
