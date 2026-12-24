-- Uses of items that cast or teach spells, by the id that items name in `use_action`.

require("lua/lib/methods")
local fill = require("lua/lib/text").fill
local menus = require("lua/iuse/menus")

local act_spellcasting = ActivityTypeId.new("ACT_SPELLCASTING")
local act_study_spell = ActivityTypeId.new("ACT_STUDY_SPELL")
local flag_use_player_energy = JsonFlagId.new("USE_PLAYER_ENERGY")

local uses = {}

---@class CastSpellOptions
---@field spell_id string
---@field level integer
---@field no_fail boolean
---@field need_worn boolean
---@field need_wielding boolean

uses.cast_spell = {
  ---@return CastSpellOptions
  read = function(options)
    assert(options.no_fail ~= nil, "no_fail is missing")
    return {
      spell_id = assert(options.spell_id, "spell_id is missing"),
      level = assert(options.level, "level is missing"),
      no_fail = options.no_fail,
      need_worn = options.need_worn or false,
      need_wielding = options.need_wielding or false,
    }
  end,
  info = function(params)
    ---@type CastSpellOptions
    local options = params.options
    local name = Spell.new(SpellTypeId.new(options.spell_id), 0):name()
    --~ %1$s: spell name, %2$i: spell level
    local lines = { { text = fill(locale.gettext("This item casts %1$s at level %2$i."), name, options.level) } }
    if options.no_fail then table.insert(lines, { text = locale.gettext("This item never fails.") }) end
    return lines
  end,
  use = function(params)
    local user, item = params.user, params.item
    ---@type CastSpellOptions
    local options = params.options
    if options.need_worn and not user:is_worn(item) then
      local text = locale.gettext("You need to wear the %1$s before activating it.")
      user:tell({ kind = MsgType.info, text = fill(text, item:full_name()) })
      return 0
    end
    if options.need_wielding and not user:is_wielding(item) then
      local text = locale.gettext("You need to wield the %1$s before activating it.")
      user:tell({ kind = MsgType.info, text = fill(text, item:full_name()) })
      return 0
    end

    local spell = Spell.new(SpellTypeId.new(options.spell_id), 0)
    local costs_energy = item:has_flag(flag_use_player_energy)
    if costs_energy and not user:get_magic():has_enough_energy(user, spell) then
      local text = locale.gettext("You lack the energy to cast %s.")
      user:tell({ kind = MsgType.info, text = fill(text, spell:name()) })
      return 0
    end
    user:assign_lua_activity({
      type = act_spellcasting,
      moves = spell:casting_time(user),
      name = options.spell_id,
    })
    local activity = user:get_activity()
    activity.values = { options.level, options.no_fail and 1 or 0, costs_energy and 1 or 0 }
    -- A drink or a pill is nowhere while the user takes it, and `targets` above refuses such items.
    activity:add_targets({ item })
    return 0
  end,
}

---@class LearnSpellOptions
---@field spells string[]

-- The study activity goes on until the next level if it starts with this many moves.
local moves_until_level = 10100

---Asks how long to study a spell that the user knows. Returns the moves, or nil if the player cancels.
---@return integer?
local pick_study_moves = function()
  local moves_per_hour = 100 * TimeDuration.from_hours(1):to_turns()
  ---@type { text: string, moves: integer }[]
  local times = {
    { text = locale.gettext("30 minutes"), moves = moves_per_hour // 2 },
    { text = locale.gettext("1 hour"), moves = moves_per_hour },
    { text = locale.gettext("2 hours"), moves = 2 * moves_per_hour },
    { text = locale.gettext("4 hours"), moves = 4 * moves_per_hour },
    { text = locale.gettext("8 hours"), moves = 8 * moves_per_hour },
    { text = locale.gettext("Until you gain a spell level"), moves = moves_until_level },
  }
  local labels = {}
  for index, time in ipairs(times) do
    labels[index] = time.text
  end
  local picked = times[menus.pick(locale.gettext("Spend how long studying?"), labels) or 0]
  return picked and picked.moves
end

---@param user Character
---@param id SpellTypeId
---@return { note: string, enable: boolean }
local study_state = function(user, id)
  local magic = user:get_magic()
  if magic:knows_spell(id) then
    local level = magic:get_spell(id):get_level()
    -- Lua has no `%u`.
    local note = fill(locale.gettext("Level %u"):gsub("%%u", "%%d"), level)
    if level < id:obj().max_level then return { note = note, enable = true } end
    return { note = note .. locale.gettext(" (Max)"), enable = false }
  end
  if magic:can_learn_spell(user, id) then return { note = locale.gettext("Study to Learn"), enable = true } end
  return { note = locale.gettext("Can't learn!"), enable = false }
end

uses.learn_spell = {
  ---@return LearnSpellOptions
  read = function(options) return { spells = options.spells or {} } end,
  info = function(params)
    ---@type LearnSpellOptions
    local options = params.options
    local first = #options.spells == 1 and locale.gettext("This can teach you a spell.")
      or locale.gettext("This can teach you a number of spells.")
    local lines = { { text = first }, { text = locale.gettext("Spells Contained:") } }
    for _, id in ipairs(options.spells) do
      table.insert(lines, { category = "SPELL", text = Spell.new(SpellTypeId.new(id), 0):name() })
    end
    return lines
  end,
  use = function(params)
    local user = params.user
    if not user:can_see_fine_details() then
      user:tell({ text = locale.gettext("It's too dark to read.") })
      return 0
    end
    ---@type LearnSpellOptions
    local options = params.options
    local menu = UiList.new()
    menu:title(locale.gettext("Study a spell:"))
    local ids = {}
    local can_study = false
    for index, name in ipairs(options.spells) do
      local id = SpellTypeId.new(name)
      ids[index] = id
      menu:add(index, Spell.new(id, 0):name())
      local state = study_state(user, id)
      local entry = assert(menu.entries[index])
      entry.ctxt = state.note
      entry.enable = state.enable
      can_study = can_study or state.enable
    end
    if not can_study then
      user:tell({ kind = MsgType.info, text = locale.gettext("You already know everything this could teach you.") })
      return 0
    end
    local id = ids[menu:query_spells(ids)]
    if not id then return 0 end

    local mode = "learn"
    ---@type integer?
    local moves = user:get_magic():time_to_learn_spell(user, id)
    if user:get_magic():knows_spell(id) then
      mode = "study"
      moves = pick_study_moves()
      if not moves then return 0 end
    end
    user:assign_lua_activity({
      type = act_study_spell,
      moves = moves,
      name = id:str(),
      str_values = { moves == moves_until_level and "gain_level" or "", mode },
    })
    return 0
  end,
}

return uses
