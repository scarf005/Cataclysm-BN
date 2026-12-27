-- Portals and keys to a pocket dimension.
local fill = require("lua/iuse/helpers").fill
local options = require("lua/iuse/read_options")
local uses = {}

---@param params ItemUseParams
local function has_charges(params)
  if params.item:ammo_remaining() < params.options.need_charges then
    return false, fill(locale.gettext("The %s doesn't have enough charges."), params.item:full_name())
  end
  return true
end

local function supports_travel()
  if gapi.supports_dimensions() then return true end
  gapi.popup("Dimensions are currently disfunctional in v1 saves. Please migrate this save to v2 or dont use the feature.")
  return false
end

---@param params ItemUseParams
local function travel(params)
  if not supports_travel() then return 0 end
  local user, opts = params.user, params.options
  local destination = opts.destination
  if destination == "" then
    user:tell({ kind = MsgType.bad, text = locale.gettext("This item has no destination configured.") })
    return 0
  end
  if not gapi.is_world_type(destination) then
    gdebug.debugmsg(("iuse_dimension_travel: destination '%s' is not a valid world_type"):format(destination))
    return 0
  end
  local current = gapi.get_current_dimension_id()
  gapi.add_msg(MsgType.debug, "[DIM_TRAVEL] Current region_type: " .. user:dimension_region())
  gapi.add_msg(MsgType.debug, "[DIM_TRAVEL] Current dim_id: '" .. current .. "'")
  gapi.add_msg(MsgType.debug, "[DIM_TRAVEL] Target destination: " .. destination)
  -- The overworld uses the empty id in save paths.
  if current == (destination == "default" and "" or destination) then
    user:tell({ kind = MsgType.info, text = locale.gettext("You are already in that dimension.") })
    gapi.add_msg(MsgType.debug, "[DIM_TRAVEL] Already in target dimension")
    return 0
  end
  if assert(params.pos:rl_dist(gapi.get_avatar():bub_pos())) > opts.travel_radius then
    local text = opts.fail_message == "" and locale.gettext("You are too far from the portal!") or locale.gettext(opts.fail_message)
    user:tell({ kind = MsgType.bad, text = text })
    return 0
  end
  local text = opts.success_message == "" and locale.gettext("You travel to another dimension!") or locale.gettext(opts.success_message)
  user:tell({ kind = MsgType.good, text = text })
  user:travel_to_world(destination)
  return gapi.get_current_dimension_id() ~= current and opts.need_charges or 0
end

---@type IuseFunctionTable
uses.dimension_travel = {
  read = function(given)
    local opts = options.with_defaults(given, { destination = "", travel_radius = 1, need_charges = 1, fail_message = "", success_message = "" })
    if opts.travel_radius < 1 then error("dimension_travel actor specified travel_radius less than 1", 0) end
    return opts
  end,
  can_use = has_charges,
  use = travel,
  on_tick = travel,
}

---@param params ItemUseParams
local function use_key(params)
  if not supports_travel() then return 0 end
  local user, key, opts = params.user, params.item, params.options
  local pocket = key:pocket_info()
  if not pocket or not pocket.initialized then
    key:create_pocket(opts)
    pocket = key:pocket_info()
    if not pocket or not pocket.initialized then
      user:tell({ kind = MsgType.bad, text = locale.gettext("Failed to initialize the pocket dimension.") })
      return 0
    end
  end

  local current = gapi.get_current_dimension_id()
  if current == pocket.id then
    user:tell({ kind = MsgType.good, text = locale.gettext("You exit the pocket dimension.") })
    if not user:exit_pocket(key) then return 0 end
  elseif current == pocket.home then
    local entry = user:enter_pocket({ key = key, special = opts.entry_mapgen })
    if not entry then
      user:tell({ kind = MsgType.bad, text = locale.gettext("The pocket dimension throws you out.") })
      return 0
    end
    user:tell({ kind = MsgType.good, text = locale.gettext("You enter the pocket dimension.") })
    user:set_pos(entry)
  else
    user:tell({ kind = MsgType.info, text = locale.gettext("You can only use this to return from or re-enter this pocket.") })
    return 0
  end
  return opts.need_charges
end

---@type IuseFunctionTable
uses.pocket_dimension = {
  read = function(given)
    local opts = options.with_defaults(given, {
      pocket_type = "pocket_dimension", entry_mapgen = "", persistent = false, need_charges = 0,
      pocket_name = "", boundary_terrain = "", lifetime_hours = 0,
    })
    if given.lifetime_hours == nil then opts.lifetime_hours = nil end
    return opts
  end,
  can_use = function(params)
    local enough, reason = has_charges(params)
    if not enough then return false, reason end
    local pocket = params.item:pocket_info()
    if pocket and pocket.expired then
      return false, fill(locale.gettext("The %s is cold and inert — the pocket dimension has collapsed."), params.item:full_name())
    end
    return true
  end,
  use = use_key,
  on_tick = use_key,
}

return uses
