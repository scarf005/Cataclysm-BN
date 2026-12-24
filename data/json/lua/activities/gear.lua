-- Work on weapons and other gear: reloading, attaching a gun mod, mending a fault, and enchanting.

local common = require("lua/activities/common")
local format = common.format

local flag_reload_one = JsonFlagId.new("RELOAD_ONE")
local flag_speedloader = JsonFlagId.new("SPEEDLOADER")

-- A gun with more dirt than this gets looser when it is reloaded.
local jammed_dirt = 7800
local max_recoil = 3000
local damage_per_level = 1000

-- Mending these faults cleans the gun.
local faults_of_dirt = { fault_gun_blackpowder = true, fault_gun_dirt = true }

---@param item Item
---@return string
local name_of = function(item) return item:tname(1, true, 0) end

---@param user Character
---@param gun Item
local make_reload_noise = function(user, gun)
  local kind = gun:get_type():obj():slot_gun()
  local volume = kind.reload_noise_volume:to_decibel()
  if volume <= 0 then return end
  local pos = user:get_pos_ms()
  local variant = gun:get_type():str()
  gapi.sound({
    pos = pos,
    volume = volume .. " dB",
    category = "activity",
    text = kind.reload_noise,
    id = "reload",
    variant = variant,
  })
  gapi.play_variant_sound("reload", variant, gapi.get_heard_volume(pos, volume .. " dB"), false)
end

---@param params LuaActivityCallbackParams
local reload_finish = function(params)
  local user = params.user
  local activity = params.activity
  local gear = activity:get_target(1)
  local ammo = activity:get_target(2)
  -- The game keeps in `index` how much to load.
  local count = activity.index
  activity:set_to_null()
  if not gear or not ammo or count <= 0 then
    gdebug.log_error("reloading: the item or its ammunition is gone")
    return
  end

  local ammo_name = name_of(ammo)
  local has_speedloader = ammo:has_flag(flag_speedloader)
  if not gear:load_ammo({ user = user, ammo = ammo, count = count }) then
    gapi.add_msg(MsgType.info, string.format(locale.gettext("Can't reload the %s."), name_of(gear)))
    return
  end

  local text = locale.gettext("You reload the %s.")
  local dirt = gear:get_var_num("dirt", 0)
  if dirt > jammed_dirt then
    text = locale.gettext("You manage to loosen some debris and make your %s somewhat operational.")
    gear:set_var_num("dirt", dirt - gapi.rng(790, 2750))
  end

  if gear:is_gun() then
    user.recoil = max_recoil
    if gear:has_flag(flag_reload_one) and not has_speedloader then
      text = locale.gettext("You insert one %2$s into the %1$s.")
    end
    make_reload_noise(user, gear)
  elseif gear:is_container() then
    text = locale.gettext("You refill the %s.")
  end
  local name = name_of(gear)
  gapi.add_msg(format(text, name, ammo_name))
end

---@param params LuaActivityCallbackParams
local gunmod_finish = function(params)
  local user = params.user
  local activity = params.activity
  local gun = activity:get_target(1)
  local mod = activity:get_target(2)
  -- The chance to attach the mod and the chance to damage the gun, in percent, and the charges that
  -- the tool in `name` uses.
  local values = activity.values
  local chance, risk, charges = values[2], values[3], values[4]
  local tool = activity.name
  activity:set_to_null()
  if not gun or not mod or not chance or not risk or not gun:accepts_gunmod(mod) then
    gdebug.log_error("attaching a gun mod: the gun and the mod do not fit or are gone")
    return
  end
  if tool ~= "" and charges and charges > 0 then user:use_charges(ItypeId.new(tool), charges) end

  local mod_name = name_of(mod)
  if gapi.rng(0, 100) <= chance then
    local text = locale.gettext("You successfully attached the %1$s to your %2$s.")
    gapi.add_msg(MsgType.good, format(text, mod_name, name_of(gun)))
    gun:put_in(mod:detach())
  elseif gapi.rng(0, 100) > risk then
    gapi.add_msg(MsgType.info, string.format(locale.gettext("You failed at installing the %s."), mod_name))
  elseif gun:mod_damage(damage_per_level) then
    for _, attached in ipairs(gun:get_gunmods()) do
      if attached:is_irremovable() then user:remove_item(attached) end
    end
    local text = locale.gettext("You failed at installing the %s and destroyed your %s!")
    gapi.add_msg(MsgType.bad, format(text, mod_name, name_of(gun)))
    gun:detach()
  else
    local text = locale.gettext("You failed at installing the %s and damaged your %s!")
    gapi.add_msg(MsgType.bad, format(text, mod_name, name_of(gun)))
  end
end

---@param params LuaActivityCallbackParams
local mend_finish = function(params)
  local user = params.user
  local activity = params.activity
  local item = activity:get_target(1)
  local fault = FaultId.new(activity.name)
  local method = activity.str_values[1]
  activity:set_to_null()
  if not item or not method or not item:has_fault(fault) then
    gdebug.log_error("mending: the item, its fault or the method is missing")
    return
  end
  local mending = item:get_mending({ fault = fault, method = method })
  if not mending then
    gdebug.log_error("mending: no method " .. method .. " for " .. fault:str())
    return
  end

  if not user:has_requirement(mending.requirement) then
    local text = locale.gettext("You are currently unable to mend the %s.")
    gapi.add_msg(MsgType.info, string.format(text, name_of(item)))
    return
  end
  user:use_requirement(mending.requirement)

  -- The mods on a gun that have the same fault are mended with it.
  local flawed = { item }
  for _, mod in ipairs(item:get_gunmods()) do
    if mod:has_fault(fault) then flawed[#flawed + 1] = mod end
  end
  for _, target in ipairs(flawed) do
    local how = assert(target:get_mending({ fault = fault, method = method }))
    target:remove_fault(fault)
    if how.leaves then target:add_fault(how.leaves) end
    if how.also_mends then target:remove_fault(how.also_mends) end
    if faults_of_dirt[fault:str()] then target:set_var_num("dirt", 0) end
    gapi.add_msg(MsgType.good, string.format(how.message, name_of(target)))
  end
end

---@param params LuaActivityCallbackParams
local enchant_turn = function(params)
  if params.activity.tools[1] then return end
  gdebug.log_error("enchanting: the item is gone")
  params.activity:set_to_null()
end

---@param params LuaActivityCallbackParams
local enchant_finish = function(params)
  local item = params.activity.tools[1]
  local furniture = params.activity.str_values[1]
  local enchanter = params.activity.str_values[2]
  if not item or not furniture or not enchanter or not FurnId.new(furniture):is_valid() then
    gdebug.log_error("enchanting: the item or the furniture is gone")
    return
  end
  local done = params.user:enchant_item({ item = item, furniture = FurnId.new(furniture), enchanter = enchanter })
  if not done then
    params.user:add_msg({
      type = MsgType.info,
      player = locale.gettext("You have insufficient items to make this enchantment."),
    })
  end
end

return {
  ENCHANT_TURN = enchant_turn,
  ENCHANT_FINISH = enchant_finish,
  GUNMOD_ADD_FINISH = gunmod_finish,
  MEND_ITEM_FINISH = mend_finish,
  RELOAD_FINISH = reload_finish,
}
