-- Uses of items that are heard, such as horns, fire weapons and instruments, by the id that items
-- name in `use_action`.

require("lua/lib/methods")
local helpers = require("lua/iuse/helpers")
local one_in, fill = helpers.one_in, helpers.fill

local effect_asthma = EffectTypeId.new("asthma")
local effect_music = EffectTypeId.new("music")
local effect_playing_instrument = EffectTypeId.new("playing_instrument")
local effect_sleep = EffectTypeId.new("sleep")
local effect_stunned = EffectTypeId.new("stunned")
local morale_music = MoraleTypeDataId.new("morale_music")

-- `success_chance` without one in JSON: every roll is higher.
local always_lights = math.mininteger
-- What `get_item_position` returns for an item that the character does not have.
local not_carried = -2147483648

local uses = {}

---@param text string Empty stays empty.
---@return string
local translated = function(text) return text ~= "" and locale.gettext(text) or "" end

---Makes a noise that the character is heard to make. Without volume there is none.
---@param opts { pos: TripointBubMs, volume: integer, category: string, text: string, id: string?, variant: string? }
function Character:make_noise(opts)
  if opts.volume <= 0 then return end
  gapi.sound({
    pos = opts.pos,
    volume = string.format("%d dB", opts.volume),
    category = opts.category,
    text = opts.text,
    id = opts.id,
    variant = opts.variant,
    source = self,
  })
end

---Says what an NPC does with a fire weapon, if the avatar sees it.
---@param text string With `%s` for the name of the NPC and of the item.
---@param item Item
function Character:show_weapon_change(text, item)
  if self:is_npc() and gapi.get_avatar():sees(self) then
    gapi.add_msg(MsgType.info, fill(text, self:disp_name(false, false), item:display_name(1)))
  end
end

---How many charges a use of the item takes. A program on a reader takes none.
---@return integer
function Item:noise_charges()
  if digital_media.is_file(self) and not self:is_tool() then return 0 end
  return self:charges_per_use()
end

---@class ManualNoiseOptions
---@field no_charges_message string
---@field use_message string
---@field noise_message string
---@field noise_id string
---@field noise_variant string
---@field noise integer Volume in dB, or 0 for none.
---@field moves integer

uses.manualnoise = {
  ---@param options table
  read = function(options)
    ---@type ManualNoiseOptions
    return {
      no_charges_message = (assert(options.no_charges_message, "needs `no_charges_message`")),
      use_message = (assert(options.use_message, "needs `use_message`")),
      noise_message = options.noise_message or "hsss",
      noise_id = options.noise_id or "misc",
      noise_variant = options.noise_variant or "default",
      noise = options.noise or 0,
      moves = options.moves or 0,
    }
  end,
  ---@param params ItemUseParams
  can_use = function(params)
    local needed = params.item:noise_charges()
    local enough = needed == 0 or params.item.charges >= needed
    return enough, locale.gettext("This tool doesn't have enough charges.")
  end,
  ---@param params ItemUseParams
  use = function(params)
    local user, item = params.user, params.item
    ---@type ManualNoiseOptions
    local options = params.options
    local needed = item:noise_charges()
    if needed ~= 0 and item.charges < needed then
      user:tell({ text = translated(options.no_charges_message) })
      return 0
    end
    user:mod_moves(-options.moves)
    user:make_noise({
      pos = params.pos,
      volume = options.noise,
      category = "activity",
      text = options.noise_message == "" and locale.gettext("Hsss") or locale.gettext(options.noise_message),
      id = options.noise_id,
      variant = options.noise_variant,
    })
    user:tell({ text = translated(options.use_message) })
    return needed
  end,
}

---@class FireWeaponOffOptions
---@field target_id string The item that it turns into. C++ reads it, to rate the weapon for an NPC.
---@field success_message string
---@field lacks_fuel_message string
---@field failure_message string
---@field noise integer Volume of the success message in dB, or 0 for none.
---@field moves integer
---@field success_chance integer It lights if a roll of 0 to 10, less the damage, is higher.

uses.fireweapon_off = {
  ---@param options table
  read = function(options)
    ---@type FireWeaponOffOptions
    return {
      target_id = (assert(options.target_id, "needs `target_id`")),
      success_message = options.success_message or "hsss",
      lacks_fuel_message = (assert(options.lacks_fuel_message, "needs `lacks_fuel_message`")),
      failure_message = options.failure_message or "hsss",
      noise = options.noise or 0,
      moves = options.moves or 0,
      success_chance = options.success_chance or always_lights,
    }
  end,
  ---@param params ItemUseParams
  can_use = function(params)
    if params.item.charges < params.item:charges_per_use() then
      return false, locale.gettext("This tool doesn't have enough charges.")
    end
    return not params.user:is_underwater(), locale.gettext("You can't do that while underwater.")
  end,
  ---@param params ItemUseParams
  use = function(params)
    local user, item = params.user, params.item
    ---@type FireWeaponOffOptions
    local options = params.options
    if item.charges <= 0 then
      user:tell({ text = translated(options.lacks_fuel_message) })
      return 0
    end

    user:mod_moves(-options.moves)
    if gapi.rng(0, 10) - item:get_damage_level(4) > options.success_chance and not user:is_underwater() then
      local message = translated(options.success_message)
      user:make_noise({ pos = params.pos, volume = options.noise, category = "combat", text = message })
      user:tell({ text = message })
      user:show_weapon_change(locale.gettext("%s activates their %s."), item)
      item:convert(ItypeId.new(options.target_id))
      item:activate()
    elseif options.failure_message ~= "" then
      user:tell({ kind = MsgType.bad, text = locale.gettext(options.failure_message) })
    end
    return item:charges_per_use()
  end,
}

---@class FireWeaponOnOptions
---@field held_message string
---@field noise_message string
---@field noise_variant string
---@field voluntary_extinguish_message string
---@field charges_extinguish_message string
---@field water_extinguish_message string
---@field auto_extinguish_message string
---@field noise integer Volume in dB, or 0 for none.
---@field noise_chance integer It is heard one time in this many.
---@field auto_extinguish_chance integer It goes out one time in this many, or never if 0.

---Puts the fire out, or keeps it burning and lets it be heard.
---@param params ItemUseParams
---@param tick boolean Whether a turn passed, rather than the user choosing this.
---@return integer
local burn = function(params, tick)
  local user, item = params.user, params.item
  ---@type FireWeaponOnOptions
  local options = params.options
  local reason ---@type string?
  local kind = MsgType.bad
  if item.charges == 0 then
    -- The item turns off when its charges run out, not here.
    user:tell({ kind = MsgType.bad, text = translated(options.charges_extinguish_message) })
  elseif user:is_underwater() then
    reason = options.water_extinguish_message
  elseif options.auto_extinguish_chance > 0 and one_in(options.auto_extinguish_chance) then
    reason = options.auto_extinguish_message
  elseif not tick then
    kind, reason = MsgType.neutral, options.voluntary_extinguish_message
  end

  if reason then
    user:tell({ kind = kind, text = translated(reason) })
    user:show_weapon_change(locale.gettext("%s deactivates their %s."), item)
    item:revert(user, false)
    item:deactivate()
    return 0
  end
  if one_in(options.noise_chance) then
    user:make_noise({
      pos = params.pos,
      volume = options.noise,
      category = "activity",
      text = translated(options.noise_message),
      id = "tool",
      variant = options.noise_variant,
    })
    user:tell({ text = translated(options.held_message) })
  end
  return item:charges_per_use()
end

uses.fireweapon_on = {
  ---@param options table
  read = function(options)
    local auto_extinguish_chance = options.auto_extinguish_chance or 0
    if auto_extinguish_chance > 0 then
      assert(options.auto_extinguish_message, "needs `auto_extinguish_message`")
    end
    ---@type FireWeaponOnOptions
    return {
      held_message = options.held_message or "hsss",
      noise_message = options.noise_message or "hsss",
      noise_variant = options.noise_variant or "default",
      voluntary_extinguish_message = (
        assert(options.voluntary_extinguish_message, "needs `voluntary_extinguish_message`")
      ),
      charges_extinguish_message = (
        assert(options.charges_extinguish_message, "needs `charges_extinguish_message`")
      ),
      water_extinguish_message = (assert(options.water_extinguish_message, "needs `water_extinguish_message`")),
      auto_extinguish_message = options.auto_extinguish_message or "",
      noise = options.noise or 0,
      noise_chance = options.noise_chance or 1,
      auto_extinguish_chance = auto_extinguish_chance,
    }
  end,
  ---@param params ItemUseParams
  use = function(params) return burn(params, false) end,
  ---@param params ItemUseParams
  on_tick = function(params) burn(params, true) end,
}

---@class InstrumentOptions
---@field speed_penalty integer Also the intensity of the effect of playing.
---@field volume integer In dB.
---@field fun integer Morale of the music, before the perception of the player.
---@field fun_bonus integer Morale per point of perception.
---@field description_frequency TimeDuration How often the message log describes the music.
---@field player_descriptions string[]
---@field npc_descriptions string[]

---Why the character cannot go on playing, as a text for the avatar and one for an NPC.
---@return string?, string?
function Character:find_playing_obstacle()
  if self:is_mounted() then
    return locale.gettext("You can't play music while mounted."),
      locale.gettext("<npcname> can't play music while mounted.")
  end
  if self:is_underwater() then
    return locale.gettext("You can't play music underwater"), locale.gettext("<npcname> can't play music underwater")
  end
  if self:has_effect(effect_sleep) or self:has_effect(effect_stunned) or self:has_effect(effect_asthma) then
    return locale.gettext("You stop playing your %s"), locale.gettext("<npcname> stops playing their %s")
  end
  return nil, nil
end

---Plays for one turn, or starts and stops.
---@param params ItemUseParams
---@param tick boolean Whether a turn passed, rather than the user choosing this.
local play = function(params, tick)
  local user, item = params.user, params.item
  ---@type InstrumentOptions
  local options = params.options
  ---@param opts { kind: MsgType, mine: string, theirs: string }
  local say = function(opts)
    local name = item:display_name(1)
    user:add_msg_player_or_npc(opts.kind, fill(opts.mine, name), fill(opts.theirs, name))
  end
  ---@param opts { kind: MsgType, mine: string, theirs: string }
  local stop = function(opts)
    say(opts)
    item:deactivate()
  end

  local mine, theirs = user:find_playing_obstacle()
  if mine and theirs then return stop({ kind = MsgType.bad, mine = mine, theirs = theirs }) end
  if not tick and item:is_active() then
    return stop({ kind = MsgType.neutral, mine = locale.gettext("You stop playing your %s"), theirs = locale.gettext("<npcname> stops playing their %s") })
  end
  -- An instrument is played only worn or wielded.
  local position = user:get_item_position(item)
  if position >= 0 or position == not_carried then
    return stop({ kind = MsgType.bad, mine = locale.gettext("You need to hold or wear %s to play it"), theirs = locale.gettext("<npcname> needs to hold or wear %s to play it") })
  end
  -- At a speed this low nobody can keep time.
  if user:get_speed() <= 25 + options.speed_penalty then
    return stop({ kind = MsgType.bad, mine = locale.gettext("You feel too weak to play your %s"), theirs = locale.gettext("<npcname> feels too weak to play their %s") })
  end
  if not item:is_active() then
    say({ kind = MsgType.good, mine = locale.gettext("You start playing your %s"), theirs = locale.gettext("<npcname> starts playing their %s") })
    item:activate()
  end
  if user:get_effect_int(effect_playing_instrument) <= options.speed_penalty then
    user:add_effect(effect_playing_instrument, TimeDuration.from_turns(2), nil, options.speed_penalty)
  end

  local description = "music"
  local morale = options.fun + options.fun_bonus * user:get_per()
  local descriptions = options.player_descriptions
  if morale >= 0 and gapi.once_every(options.description_frequency) then
    if #descriptions > 0 and user:is_avatar() then
      description = locale.gettext(descriptions[gapi.rng(1, #descriptions)] --[[@as string]])
    end
  elseif morale < 0 and gapi.once_every(TimeDuration.from_minutes(1)) then
    description = user:is_avatar() and locale.gettext("You produce an annoying sound")
      or fill(locale.gettext("%s produces an annoying sound"), user:disp_name(false, false))
  elseif #options.npc_descriptions > 0 and user:is_npc() then
    local what = options.npc_descriptions[gapi.rng(1, #options.npc_descriptions)] --[[@as string]]
    description = fill(locale.gettext("%1$s %2$s"), user:disp_name(false, false), what)
  end

  local pos = user:get_pos_ms()
  local volume = string.format("%d dB", options.volume)
  gapi.sound({
    pos = pos,
    volume = volume,
    category = "music",
    text = description,
    id = morale >= 0 and "musical_instrument" or "musical_instrument_bad",
    variant = item:get_type():str(),
    source = user,
    -- Monsters hear music without knowing whose side the player is on.
    monster_faction = false,
  })
  -- Sounds do not describe what the listener makes, so the music is told here.
  if not user:has_effect(effect_music) and user:can_hear(pos, volume) then
    if user:is_avatar() and description ~= "music" then gapi.add_msg(MsgType.info, description) end
    user:add_effect(effect_music, TimeDuration.from_turns(1))
    user:add_morale(
      morale_music,
      morale > 0 and 1 or -1,
      morale,
      TimeDuration.from_minutes(5),
      TimeDuration.from_minutes(2),
      true
    )
  end
end

uses.musical_instrument = {
  ---@param options table
  read = function(options)
    local frequency = assert(options.description_frequency, "needs `description_frequency`")
    ---@type InstrumentOptions
    return {
      speed_penalty = options.speed_penalty or 10,
      volume = (assert(options.volume, "needs `volume`")),
      fun = (assert(options.fun, "needs `fun`")),
      fun_bonus = options.fun_bonus or 0,
      -- A number counts turns.
      description_frequency = type(frequency) == "number" and TimeDuration.from_turns(math.floor(frequency))
        or TimeDuration.parse(frequency),
      player_descriptions = options.player_descriptions or {},
      npc_descriptions = options.npc_descriptions or {},
    }
  end,
  ---@param params ItemUseParams
  can_use = function(params)
    if params.user:is_underwater() then return false, locale.gettext("You can't do that while underwater.") end
    return not params.user:is_mounted(), locale.gettext("You can't do that while mounted.")
  end,
  ---@param params ItemUseParams
  use = function(params)
    play(params, false)
    return 0
  end,
  ---@param params ItemUseParams
  on_tick = function(params) play(params, true) end,
}

return uses
