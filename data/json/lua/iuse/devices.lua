-- Uses of masks, tanks, towels, tool mods, cages and other gadgets, by the id that items name in `use_action`.

require("lua/lib/methods")
local helpers = require("lua/iuse/helpers")
local one_in = helpers.one_in
local fill = helpers.fill

local effect_boomered = EffectTypeId.new("boomered")
local effect_glowing = EffectTypeId.new("glowing")
local effect_slimed = EffectTypeId.new("slimed")
local flag_cbm_scanned = JsonFlagId.new("CBM_SCANNED")
local flag_heats_food = JsonFlagId.new("HEATS_FOOD")
local flag_place_randomly = JsonFlagId.new("PLACE_RANDOMLY")
local flag_use_ups = JsonFlagId.new("USE_UPS")
local flag_vehicle = JsonFlagId.new("VEHICLE")
local flag_wet = JsonFlagId.new("WET")
local item_towel = ItypeId.new("towel")
local item_towel_soiled = ItypeId.new("towel_soiled")
local item_towel_wet = ItypeId.new("towel_wet")
local item_ups = ItypeId.new("UPS")
local morale_feeling_good = MoraleTypeDataId.new("morale_feeling_good")
local morale_wet = MoraleTypeDataId.new("morale_wet")

local dead_tired = 383
-- Name of the variable that overrides the protection of a mask from the environment.
local env_resist = "overwrite_env_resist"

local uses = {}

---Turns an item with an id such as `thing_on` into its inactive version, `thing`.
function Item:switch_to_base()
  local base = self:get_type():str():gsub("_[^_]*$", "")
  self:convert(ItypeId.new(base))
  self:deactivate()
end

---Uses up the power for the scan of a corpse. Returns false if there is too little.
---@param params ItemUseParams
---@param charges integer
---@return boolean
local pay_for_scan = function(params, charges)
  local user, item = params.user, params.item
  local missing = charges - item:ammo_consume(charges, params.pos)
  if missing <= 0 then return true end
  return gapi.is_carrying(user, item) and item:has_flag(flag_use_ups) and user:use_charges_if_avail(item_ups, missing)
end

---@param found { corpse: Item, bionics: Item[] }
function Character:report_bionics(found)
  local names = {}
  for _, bionic in ipairs(found.bionics) do
    table.insert(names, bionic:get_type():obj():get_name(1))
  end
  local direction = gapi.direction_from(found.corpse:bub_pos() - self:get_pos_ms())
  local text = locale.gettext("A %1$s located %2$s contains %3$s.")
  self:tell({
    kind = MsgType.good,
    text = fill(text, found.corpse:display_name(1), gapi.direction_name(direction), table.concat(names, ", ")),
  })
end

---@param params ItemUseParams
local autoclave = function(params)
  gapi.call_builtin_examine("autoclave_empty", params.user, params.pos)
  return 0
end

uses.AUTOCLAVE = { use = autoclave, on_tick = autoclave }

uses.NOTE_BIONICS = {
  ---@param params ItemUseParams
  use = function(params)
    params.item:revert(params.user, true)
    params.item:deactivate()
    return 0
  end,
  ---Scans each corpse in view that this character has not scanned yet.
  ---@param params ItemUseParams
  on_tick = function(params)
    local user, item, map = params.user, params.item, gapi.get_map()
    if not user:is_avatar() then return end
    if not item:units_sufficient(user) then
      item:revert(user, true)
      item:deactivate()
      return
    end
    local scanner = user:getID():get_value()
    local corpses = map:get_active_items_in_radius({
      pos = params.pos,
      radius = gapi.get_option_int("PICKUP_RANGE"),
      kind = "bionic_scannable_corpse",
    })
    for _, corpse in ipairs(corpses) do
      if corpse:is_corpse() and corpse:get_var_num("bionics_scanned_by", -1) ~= scanner then
        map:refresh_visibility()
        if user:sees(corpse:bub_pos()) then
          local bionics = {}
          for _, part in ipairs(corpse:get_components()) do
            if part:is_bionic() then table.insert(bionics, part) end
          end
          if not pay_for_scan(params, math.max(1, #bionics)) then
            local text = locale.gettext("Your %s doesn't have enough power for the %s")
            user:tell({ kind = MsgType.bad, text = string.format(text, item:full_name(), corpse:display_name(1)) })
            item:revert(user, true)
            item:deactivate()
            return
          end
          corpse:set_var_num("bionics_scanned_by", scanner)
          if #bionics > 0 then
            corpse:set_flag(flag_cbm_scanned)
            user:report_bionics({ corpse = corpse, bionics = bionics })
          end
        end
      end
    end
  end,
}

---@param params ItemUseParams
uses.TELEPORT = function(params)
  local user, item = params.user, params.item
  if user:is_npc() or user:is_kept_by_riding() or not item:ammo_sufficient() then return 0 end
  user:mod_moves(-100)
  user:teleport()
  return item:charges_per_use()
end

uses.DIVE_TANK = {
  ---@param params ItemUseParams
  use = function(params)
    local user, item = params.user, params.item
    if item.charges == 0 then
      user:tell({ text = string.format(locale.gettext("Your %s is empty."), item:full_name()) })
    elseif item:is_active() then
      user:tell({ text = locale.gettext("You turn off the regulator and close the air valve.") })
      item:set_var_num(env_resist, 0)
      item:switch_to_base()
    elseif not user:is_worn(item) then
      user:tell({ text = locale.gettext("You should wear it first.") })
    else
      user:tell({ text = locale.gettext("You turn on the regulator and open the air valve.") })
      item:set_var_num(env_resist, item:get_filtered_env_resist())
      item:convert(ItypeId.new(item:get_type():str() .. "_on"))
      item:activate()
    end
    return item:charges_per_use()
  end,
  ---@param params ItemUseParams
  on_tick = function(params)
    local user, item = params.user, params.item
    if user:is_worn(item) then
      if user:is_underwater() and user.oxygen < 10 then user.oxygen = user.oxygen + 20 end
      if one_in(15) then
        local text = locale.gettext("You take a deep breath from your %s.")
        user:tell({ kind = MsgType.bad, text = string.format(text, item:full_name()) })
      end
      if item.charges == 0 and item:get_var_num(env_resist, -1) ~= 0 then
        local text = locale.gettext("Air in your %s runs out.")
        user:tell({ kind = MsgType.bad, text = string.format(text, item:full_name()) })
        -- The game turns the empty tank off after this last turn.
        item:set_var_num(env_resist, 0)
      end
    elseif item:is_active() then
      -- The regulator gives air only to someone who breathes from it.
      item:set_var_num(env_resist, 0)
      if item.charges > 0 then item:switch_to_base() end
    end
  end,
}

function Item:close_empty_mask()
  if self.charges ~= 0 then return end
  self:set_var_num(env_resist, 0)
  self:deactivate()
end

uses.GASMASK = {
  info = function()
    return locale.gettext(
      "Can be activated to <good>increase environmental protection</good>.  Will consume charges when active, but <info>only when environmental hazards are present</info>."
    )
  end,
  ---@param params ItemUseParams
  use = function(params)
    local user, item = params.user, params.item
    if item.charges == 0 then
      user:tell({ text = string.format(locale.gettext("Your %s don't have a filter."), item:full_name()) })
    else
      user:tell({ text = string.format(locale.gettext("You prepared your %s."), item:full_name()) })
      item:activate()
      item:set_var_num(env_resist, item:get_filtered_env_resist())
    end
    item:close_empty_mask()
    return item:charges_per_use()
  end,
  ---@param params ItemUseParams
  on_tick = function(params)
    local user, item = params.user, params.item
    if user:is_worn(item) then
      local gas = gapi.get_map():gas_absorption_at(params.pos)
      if gas > 0 then
        local absorbed = item:get_var_num("gas_absorbed", 0) + gas
        if absorbed >= 100 then
          item:ammo_consume(1, user:get_pos_ms())
          absorbed = 0
        end
        item:set_var_num("gas_absorbed", absorbed)
      end
      if item.charges == 0 then
        user:add_msg_player_or_npc(
          MsgType.bad,
          string.format(locale.gettext("Your %s requires new filter!"), item:full_name()),
          locale.gettext("<npcname> needs new gas mask filter!")
        )
      end
    end
    item:close_empty_mask()
  end,
}

---Takes slime and dirt off the user, or water if there is none. Returns how long that takes, or nil.
---@param params ItemUseParams
---@return integer?
local wipe = function(params)
  local user, item = params.user, params.item
  local dirt = 0
  for _, effect in ipairs({ effect_slimed, effect_boomered, effect_glowing }) do
    if user:has_effect(effect) then
      dirt = dirt + 1
      user:remove_effect(effect)
    end
  end
  if dirt > 0 then
    local text = locale.gettext("You use the %s to clean yourself off, saturating it with slime!")
    user:tell({ text = string.format(text, item:full_name()) })
    if item:get_type() == item_towel then item:convert(item_towel_soiled) end
    return 50 * dirt
  end
  if user:has_morale(morale_wet) then
    user:rem_morale(morale_wet)
    user:dry_body()
    local text = locale.gettext("You use the %s to dry off, saturating it with water!")
    user:tell({ text = string.format(text, item:full_name()) })
    item:set_counter(TimeDuration.from_minutes(30):to_turns())
    return 50
  end
  user:tell({ text = string.format(locale.gettext("You are already dry, the %s does nothing."), item:full_name()) })
end

---@param params ItemUseParams
uses.TOWEL = function(params)
  local user, item = params.user, params.item
  if item:has_flag(flag_wet) then
    local text = locale.gettext("That %s is too wet to soak up any more liquid!")
    user:tell({ kind = MsgType.info, text = string.format(text, item:full_name()) })
    return item:charges_per_use()
  end
  local moves = wipe(params)
  if moves then
    user:mod_moves(-moves)
    if item:get_type() == item_towel then item:convert(item_towel_wet) end
    -- A wet item dries while it is active.
    item:set_flag(flag_wet)
    item:activate()
  end
  return item:charges_per_use()
end

---Makes a use that turns a flag of the item on and off.
---@param opts { flag: JsonFlagId, on: (fun(): string), off: fun(): string }
---@return fun(params: ItemUseParams): integer
local toggle = function(opts)
  return function(params)
    local item = params.item
    local set = not item:has_flag(opts.flag)
    if set then
      item:set_flag(opts.flag)
    else
      item:unset_flag(opts.flag)
    end
    params.user:tell({ text = string.format(set and opts.on() or opts.off(), item:full_name()) })
    return 0
  end
end

uses.TOGGLE_HEATS_FOOD = toggle({
  flag = flag_heats_food,
  on = function()
    return locale.gettext("You will try to use %s to heat food next time you eat something that should be eaten hot.")
  end,
  off = function() return locale.gettext("You will no longer use %s to heat food.") end,
})

uses.TOGGLE_UPS_CHARGING = toggle({
  flag = flag_use_ups,
  on = function() return locale.gettext("You will recharge the %s using any available Unified Power System.") end,
  off = function() return locale.gettext("You will no longer recharge the %s via UPS.") end,
})

---Items from older mods name these uses of a hotplate or heat pack.
uses.HOTPLATE = uses.TOGGLE_HEATS_FOOD
uses.HEAT_FOOD = uses.TOGGLE_HEATS_FOOD
uses.HEATPACK = uses.TOGGLE_HEATS_FOOD

---@param params ItemUseParams
uses.UNFOLD_GENERIC = function(params)
  local user, item, map = params.user, params.item, gapi.get_map()
  if user:is_kept_by_diving() or user:is_kept_by_riding() then return 0 end
  local pos = user:get_pos_ms()
  local vehicle = map:unfold_vehicle({
    pos = pos,
    name = item:get_var_str("vehicle_name", ""),
    type = item:get_var_str("vehicle_id", "none"),
    parts = item:get_var_str("folding_bicycle_parts", ""),
  })
  if not vehicle then
    local text = locale.gettext("There's no room to unfold the %s.")
    user:tell({ kind = MsgType.info, text = string.format(text, item:full_name()) })
    return 0
  end
  vehicle:set_owner(user)
  map:board_vehicle_at(pos, user)
  local own_text = item:get_var_str("unfold_msg", "")
  local text = own_text ~= "" and locale.gettext(own_text)
    or locale.gettext("You painstakingly unfold the %s and make it ready to ride.")
  user:tell({ text = string.format(text, vehicle:name()) })
  user:mod_moves(-math.floor(item:get_var_num("moves", 5)))
  return 1
end

---@param params ItemUseParams
uses.GUN_CLEAN = function(params)
  local user = params.user
  local gun = gapi.choose_item({
    title = locale.gettext("Select the firearm to clean or mend"),
  })
  local problem
  if not gun then
    problem = locale.gettext("You do not have that item!")
  elseif not gun:is_firearm() then
    problem = locale.gettext("That isn't a firearm!")
  elseif not gun:needs_mending() then
    problem = locale.gettext("There's nothing you can clean or mend with this.")
  else
    gapi.mend_item(gun)
    return 0
  end
  user:tell({ kind = MsgType.info, text = problem })
  return 0
end

---@param params ItemUseParams
uses.GUNMOD_ATTACH = function(params)
  local gun = gapi.choose_gun_for_mod(params.item)
  if gun then
    gun:install_mod(params.item)
  else
    gapi.add_msg(MsgType.info, locale.gettext("Never mind."))
  end
  return 0
end

---@param params ItemUseParams
uses.TOOLMOD_ATTACH = function(params)
  local mod = params.item
  local tool = gapi.inv_map_splice({
    title = locale.gettext("Select tool to modify"),
    failure = locale.gettext("You don't have compatible tools."),
    radius = 1,
    ---@param found { item: Item }
    check = function(found) return found.item:takes_toolmod(mod) end,
  })
  if not tool then
    gapi.add_msg(MsgType.info, locale.gettext("Never mind."))
  elseif not tool:install_mod(mod) then
    params.user:tell({ kind = MsgType.info, text = locale.gettext("You cancel unloading the tool.") })
  end
  return 0
end

---The vehicle to siphon: the one next to the avatar, or the one that the player picks among several.
---@return WrappedVehicle? vehicle
---@return boolean? cancelled
local choose_vehicle_to_siphon = function()
  local map = gapi.get_map()
  ---@type WrappedVehicle?
  local only
  for _, tile in ipairs(map:points_in_radius(gapi.get_avatar():get_pos_ms(), 1)) do
    local found = map:get_vehicle_at(tile)
    if found and only and not found:is_same(only) then
      local pos = gapi.choose_adjacent_highlight(
        locale.gettext("Siphon from where?"),
        locale.gettext("There is nothing to siphon nearby."),
        ---@param near TripointBubMs
        function(near) return map:get_vehicle_at(near) ~= nil end
      )
      return pos and map:get_vehicle_at(pos), pos == nil
    end
    only = only or found
  end
  return only
end

---@param params ItemUseParams
uses.SIPHON = function(params)
  local user = params.user
  if user:is_kept_by_riding() then return 0 end
  local vehicle, cancelled = choose_vehicle_to_siphon()
  if cancelled then return 0 end
  if not vehicle then
    user:tell({ kind = MsgType.info, text = locale.gettext("There's no vehicle there.") })
    return 0
  end
  vehicle:siphon()
  return params.item:charges_per_use()
end

---@param params ItemUseParams
---@return integer
local release = function(params)
  local user, cage = params.user, params.item
  -- Releasing the monster erases the name.
  local name = cage:get_var_str("contained_name", "")
  -- A cage that is used on an empty tile opens there.
  if cage:release_monster(params.pos) then return 0 end
  if cage:has_flag(flag_place_randomly) then
    if not cage:release_monster(user:get_pos_ms(), 1) then
      user:tell({ text = string.format(locale.gettext("There is no place to put the %s."), name) })
    end
    return 0
  end
  local pos = gapi.choose_adjacent(string.format(locale.gettext("Place the %s where?"), name))
  if not pos then return 0 end
  if cage:release_monster(pos) then
    user:tell({ text = string.format(locale.gettext("You release the %s."), name) })
  else
    local text = locale.gettext("You cannot place the %s there!")
    user:tell({ kind = MsgType.info, text = string.format(text, name) })
  end
  return 0
end

---@type table<string, MonsterSize>
local sizes = {
  TINY = MonsterSize.TINY,
  SMALL = MonsterSize.SMALL,
  MEDIUM = MonsterSize.MEDIUM,
  LARGE = MonsterSize.LARGE,
  HUGE = MonsterSize.HUGE,
}

---@param params ItemUseParams
---@return integer
local capture = function(params)
  local user, cage = params.user, params.item
  local capacity = sizes[cage:get_type():obj().properties.creature_size_capacity]
  if not capacity then
    error(string.format("%s has no valid creature_size_capacity", cage:get_type():str()))
  end
  local pos = gapi.choose_adjacent_highlight(
    string.format(locale.gettext("Grab which creature to place in the %s?"), cage:full_name()),
    locale.gettext("There is no creature nearby you can capture."),
    ---@param near TripointBubMs
    function(near) return gapi.get_monster_at(near) ~= nil end
  )
  if not pos then
    local text = locale.gettext("You cannot use a %s there.")
    user:tell({ kind = MsgType.info, text = string.format(text, cage:full_name()) })
    return 0
  end
  local monster = gapi.get_monster_at(pos)
  if not monster then
    gapi.add_msg(string.format(locale.gettext("The %s can't capture nothing"), cage:full_name()))
    return 0
  end
  local name = monster:get_type():obj():nname(1)
  if monster:get_size() > capacity then
    local text = locale.gettext("The %1$s is too big to put in your %2$s.")
    user:tell({ kind = MsgType.info, text = fill(text, name, cage:full_name()) })
    return 0
  end
  -- A friendly monster goes in by itself, and a weak one is easier to capture.
  if monster.friendly ~= 0 or one_in(monster:hp_percentage() // 10) then
    user:tell({ text = fill(locale.gettext("You capture the %1$s in your %2$s."), name, cage:full_name()) })
    cage:contain_monster(pos)
    return 0
  end
  local text = locale.gettext("The %1$s avoids your attempts to put it in the %2$s.")
  user:tell({ kind = MsgType.bad, text = fill(text, name, cage:get_type():obj():get_name(1)) })
  user:mod_moves(-100)
  return 0
end

---@param params ItemUseParams
uses.CAPTURE_MONSTER_ACT = function(params)
  local user = params.user
  if user:is_mounted() then
    user:tell({ kind = MsgType.info, text = locale.gettext("You cannot capture a creature mounted.") })
    return 0
  end
  if params.item:has_var("contained_name") then return release(params) end
  return capture(params)
end

---@param params ItemUseParams
uses.CAPTURE_MONSTER_VEH = function(params)
  local user, item = params.user, params.item
  if user:is_kept_by_riding() then return 0 end
  if not item:has_flag(flag_vehicle) then
    local text = locale.gettext("The %s must be installed in a vehicle before being loaded.")
    user:tell({ kind = MsgType.info, text = string.format(text, item:full_name()) })
    return 0
  end
  uses.CAPTURE_MONSTER_ACT(params)
  return 0
end

---@param params ItemUseParams
uses.AMPUTATE = function(params)
  if not params.item:ammo_sufficient() then return 0 end
  local patient = gapi.get_character_at(params.pos)
  if not patient then
    gapi.add_msg(MsgType.info, locale.gettext("Nevermind."))
    return 0
  end
  local parts = patient:get_all_body_parts(false)
  local menu = UiList.new()
  menu:text(locale.gettext("Select body part to amputate:"))
  for i, part in ipairs(parts) do
    menu:add(i, gapi.body_part_name(part))
  end
  local part = parts[menu:query()]
  if not part then
    gapi.add_msg(MsgType.info, locale.gettext("Nevermind."))
    return 0
  end
  gapi.add_msg(MsgType.bad, string.format(locale.gettext("Body part removed: %s"), gapi.body_part_name(part)))
  patient:remove_body_part(part)
  return params.item:charges_per_use()
end

uses.BULLET_VIBE_ON = {
  ---@param params ItemUseParams
  use = function(params)
    local item = params.item
    params.user:tell({ text = string.format(locale.gettext("The %s turns off."), item:display_name(1)) })
    item:switch_to_base()
    return item:charges_per_use()
  end,
  ---@param params ItemUseParams
  on_tick = function(params)
    local user, item = params.user, params.item
    if user:get_fatigue() > dead_tired then
      local text = locale.gettext("You're too tired for a good time. You shut off your %s.")
      user:tell({ text = string.format(text, item:display_name(1)) })
      item:switch_to_base()
    elseif gapi.is_carrying(user, item) and gapi.once_every(TimeDuration.from_minutes(2)) then
      -- Rarely, so that it does not tire the user out.
      user:add_morale(
        morale_feeling_good,
        1,
        30,
        TimeDuration.from_minutes(20),
        TimeDuration.from_minutes(10),
        true
      )
      user:mod_fatigue(1)
    end
  end,
}

return uses
