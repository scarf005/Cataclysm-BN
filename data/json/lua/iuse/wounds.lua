-- The use that burns wounds shut, by the id that items name in `use_action`.

require("lua/lib/methods")
local fill = require("lua/iuse/helpers").fill
local options_lib = require("lua/iuse/read_options")

local effect_bite = EffectTypeId.new("bite")
local effect_bleed = EffectTypeId.new("bleed")
local trait_nopain = MutationBranchId.new("NOPAIN")
local type_fire = ItypeId.new("fire")
local pain_traits = {
  MutationBranchId.new("MASOCHIST"),
  MutationBranchId.new("MASOCHIST_MED"),
  MutationBranchId.new("CENOBITE"),
}

local uses = {}

---@class CauterizeOptions
---@field cost integer Charges without a flame. Below 0, what the tool needs for one use.
---@field flame boolean Takes 4 charges of fire instead of those of the tool.

---Whether the character has a trait that finds joy in pain.
---@return boolean
function Character:enjoys_pain()
  for _, trait in ipairs(pain_traits) do
    if self:has_trait(trait) then return true end
  end
  return false
end

---Burns a wound that the character chooses.
---@param opts { tool: Item, force: boolean } With `force`, a healthy part will do.
---@return boolean burnt
function Character:cauterize(opts)
  local part = self:treat_wound({
    item = opts.tool,
    force = opts.force,
    limb_power = -2,
    head_power = -2,
    torso_power = -2,
    bleed = 1,
    bite = 0.5,
    move_cost = 100,
  })
  if not part then return false end
  self:tell({ kind = MsgType.neutral, text = locale.gettext("You cauterize yourself.") })
  if self:has_trait(trait_nopain) then
    self:tell({ kind = MsgType.neutral, text = locale.gettext("It itches a little.") })
  else
    self:mod_pain(15)
    self:tell({ kind = MsgType.bad, text = locale.gettext("It hurts like hell!") })
  end
  if self:has_effect(effect_bite, part) then self:add_effect(effect_bite, TimeDuration.from_minutes(260), part) end
  self:set_moves(0)
  return true
end

---@type IuseFunctionTable
uses.cauterize = {
  read = function(given) return options_lib.with_defaults(given, { cost = -1, flame = true }) end,
  can_use = function(params)
    ---@type CauterizeOptions
    local options = params.options
    local user, tool = params.user, params.item
    if not user:has_effect(effect_bite) and not user:has_effect(effect_bleed) and not user:enjoys_pain() then
      return false, locale.gettext("You are not bleeding or bitten, there is no need to cauterize yourself.")
    end
    if user:is_mounted() then return false, locale.gettext("You cannot cauterize while mounted.") end
    if options.flame then
      if not user:has_charges(type_fire, 4) then
        return false,
          locale.gettext("You need a source of flame (4 charges worth) before you can cauterize yourself.")
      end
    elseif not tool:units_sufficient(user) then
      local text = locale.gettext("You need at least %d charges to cauterize wounds.")
      return false, fill(text, tool:ammo_required())
    end
    if user:is_underwater() then return false, locale.gettext("You can't do that while underwater.") end
    return true
  end,
  use = function(params)
    ---@type CauterizeOptions
    local options = params.options
    local user, tool = params.user, params.item
    if user:is_kept_by_riding() then return 0 end
    local wounded = user:has_effect(effect_bite) or user:has_effect(effect_bleed)
    if
      not wounded
      and not (user:enjoys_pain() and gapi.query_yn(locale.gettext("Cauterize yourself for fun?")))
    then
      return 0
    end
    if not user:cauterize({ tool = tool, force = not wounded }) then return 0 end
    if options.flame then
      user:use_charges(type_fire, 4)
      return 0
    end
    return options.cost >= 0 and options.cost or tool:ammo_required()
  end,
}

return uses
