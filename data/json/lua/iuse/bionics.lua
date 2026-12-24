-- The use of a compact bionics module, by the id that items name in `use_action`.

local fault_nonsterile = FaultId.new("fault_bionic_nonsterile")
local trait_debug_bionics = MutationBranchId.new("DEBUG_BIONICS")
local trait_infresist = MutationBranchId.new("INFRESIST")

local uses = {}

---@param bionic BionicDataId
---@return boolean
function Character:has_upgrade_of(bionic)
  for _, upgrade in ipairs(bionic:obj():available_upgrades()) do
    if self:has_bionic(BionicDataId.new(upgrade)) then return true end
  end
  return false
end

---@type IuseFunctionTable
uses.install_bionic = {
  check = function(params)
    if not params.type:slot_bionic() then return "it is not a bionic" end
  end,
  can_use = function(params)
    local user, item = params.user, params.item
    if not item:is_bionic() then return false end
    local bionic = item:get_type():obj():slot_bionic().bionic_id
    if user:is_mounted() then return false, locale.gettext("You can't install bionics while mounted.") end
    if not user:has_trait(trait_debug_bionics) then
      if not gapi.get_option_bool("MANUAL_BIONIC_INSTALLATION") then
        return false, locale.gettext("You can't self-install bionics.")
      end
      if item:has_fault(fault_nonsterile) and not user:has_trait(trait_infresist) then
        return false, locale.gettext("This CBM is not sterile, you can't install it.")
      end
      if user:get_power_storage_room() < bionic:obj().capacity then
        return false, locale.gettext("Max power capacity already reached")
      end
    end

    if user:has_bionic(bionic) and not bionic:obj():has_flag("MULTIINSTALL") then
      return false, locale.gettext("You have already installed this bionic.")
    end
    local upgraded = BionicDataId.new(bionic:obj():upgraded_bionic())
    if not upgraded:is_null() and not user:has_bionic(upgraded) then return false, locale.gettext("There is nothing to upgrade.") end
    if user:has_upgrade_of(bionic) then return false, locale.gettext("You have a superior version installed.") end
    return true
  end,
  use = function(params)
    local user, item = params.user, params.item
    local type = item:get_type()
    if not user:operate({ install = type, installer = user, manual = true, check = true }) then return 0 end
    local installed = user:operate({ install = type, installer = user, manual = true })
    return installed and item:charges_per_use() or 0
  end,
}

return uses
