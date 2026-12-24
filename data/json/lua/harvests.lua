-- What a grown crop gives if it is more than the fruit of its seed, by the name that `harvest_action` of the seed gives.

local common = require("lua/examine_common")
local crumble = require("lua/examine_plants").fungus

local trait_dependent = MutationBranchId.new("M_DEPENDENT")
local trait_defender = MutationBranchId.new("M_DEFENDER")
local trait_spores = MutationBranchId.new("M_SPORES")
local trait_fertile = MutationBranchId.new("M_FERTILE")
local trait_mycus = MutationBranchId.new("THRESH_MYCUS")

-- The thirst of someone who is more than very thirsty.
local very_thirsty = 240

---@class HarvestParams
---@field user Character
---@field pos TripointBubMs
---@field seed Item
---@field from_activity boolean

local harvests = {}

---@param params HarvestParams
harvests.fungal_flower = function(params)
  crumble({ user = params.user, pos = params.pos })
  gapi.get_map():clear_items_at(params.pos)
end

---@param params HarvestParams
harvests.marloss_flower = function(params)
  local user, pos = params.user, params.pos
  harvests.fungal_flower(params)
  if
    user:has_trait(trait_dependent)
    and (user:get_kcal_percent() < 0.8 or user:get_thirst() > very_thirsty)
  then
    common.set_ter(pos, "t_marloss")
    gapi.add_msg(
      MsgType.info,
      locale.gettext(
        "We have altered this unit's configuration to extract and provide local nutriment.  The Mycus provides."
      )
    )
  elseif
    user:has_trait(trait_defender)
    or ((user:has_trait(trait_spores) or user:has_trait(trait_fertile)) and common.one_in(2))
  then
    gapi.place_critter_around(MonsterTypeId.new("mon_fungal_blossom"), pos, 0)
    gapi.add_msg(
      MsgType.info,
      locale.gettext("The seed blooms forth!  We have brought true beauty to this world.")
    )
  elseif user:has_trait(trait_mycus) or common.one_in(4) then
    common.set_furn(pos, "f_flower_marloss")
    gapi.add_msg(MsgType.info, locale.gettext("The seed blossoms rather rapidly…"))
  else
    common.set_furn(pos, "f_flower_fungal")
    gapi.add_msg(MsgType.info, locale.gettext("The seed blossoms into a flower-looking fungus."))
  end
end

return harvests
