-- The use that writes on items and on the ground, by the id that items name in `use_action`.

require("lua/lib/methods")
local fill = require("lua/iuse/helpers").fill
local menus = require("lua/iuse/menus")
local options_lib = require("lua/iuse/read_options")

local default_materials = { "wood", "plastic", "glass", "chitin", "iron", "steel", "silver", "bone" }

local uses = {}

---@class InscribeOptions
---@field cost integer Charges for an item. Below 0, what the tool needs for one use.
---@field on_items boolean
---@field on_terrain boolean
---@field material_restricted boolean Only on `material_whitelist`.
---@field material_whitelist string[]
---@field verb string Such as "Carve".
---@field gerund string Such as "Carved". The description of the item shows it.

---@param materials string[]
---@return boolean
function Item:is_made_of_named(materials)
  for _, material in ipairs(materials) do
    if self:is_made_of(MaterialTypeId.new(material)) then return true end
  end
  return false
end

---Asks for a text and puts it on an item. An empty text takes the old one off.
---@param opts { tool: Item, options: InscribeOptions }
---@return boolean written
function Item:inscribe(opts)
  local options = opts.options
  local verb = locale.gettext(options.verb)
  if self:get_type():obj().phase ~= Phase.solid then
    gapi.add_msg(MsgType.info, locale.gettext("You can't inscribe an item that isn't solid!"))
    return false
  end
  if options.material_restricted and not self:is_made_of_named(options.material_whitelist) then
    local text = locale.gettext("You can't %1$s %2$s because of the material it is made of.")
    gapi.add_msg(MsgType.info, fill(text, verb:lower(), self:display_name(1)))
    return false
  end

  local meaning = menus.pick(
    fill(locale.gettext("%s meaning?"), verb),
    { locale.gettext("It's a label"), locale.gettext("It's a note") }
  )
  if not meaning then return false end
  local variable = meaning == 1 and "item_label" or "item_note"

  local has_text = self:has_var(variable)
  --~ %1$s: gerund (e.g. carved), %2$s: item name
  local where = fill(locale.pgettext("carving", "%1$s on the %2$s is: "), locale.gettext(options.gerund), self:type_name(1))
  local popup = PopupInputStr.new()
  popup:title(fill(locale.gettext("%s what?"), verb))
  popup:width(64)
  popup:text(has_text and self:get_var_str(variable, "") or "")
  popup:desc((has_text and locale.gettext("(To delete, clear the text and confirm)\n") or "") .. where)
  popup:identifier("inscribe_item")
  popup:max_length(128)
  local text = popup:query_text()
  if not text then return false end
  if text == "" then
    self:erase_var(variable)
    self:erase_var(variable .. "_tool")
  else
    self:set_var_str(variable, text)
    self:set_var_str(variable .. "_tool", opts.tool:get_type():str())
  end
  return true
end

---@type IuseFunctionTable
uses.inscribe = {
  read = function(given)
    local options = options_lib.with_defaults(given, {
      cost = -1,
      on_items = true,
      on_terrain = false,
      material_restricted = true,
      material_whitelist = default_materials,
      verb = "Carve",
      gerund = "Carved",
    })
    if not options.on_items and not options.on_terrain then
      error('at least one of "on_items" or "on_terrain" should be true', 0)
    end
    return options
  end,
  use = function(params)
    ---@type InscribeOptions
    local options = params.options
    local user, tool = params.user, params.item
    local verb = locale.gettext(options.verb)
    local on_ground = options.on_terrain
    if options.on_terrain and options.on_items then
      local target = menus.pick(
        fill(locale.gettext("%s on what?"), verb),
        { locale.gettext("The terrain"), locale.gettext("An item") }
      )
      if not target then return 0 end
      on_ground = target == 1
    end
    if on_ground then
      local pos = gapi.choose_adjacent(locale.gettext("Write where?"))
      if not pos then return 0 end
      return user:write_on_ground({ pos = pos, prompt = fill(locale.gettext("%s what?"), verb), tool = tool })
    end

    local target = gapi.choose_item({ title = locale.gettext("Inscribe which item?") })
    if not target then
      user:tell({ kind = MsgType.info, text = locale.gettext("Never mind.") })
      return 0
    end
    if target == tool then
      user:tell({ text = fill(locale.gettext("You try to bend your %s, but fail."), tool:full_name()) })
      return 0
    end
    if not target:inscribe({ tool = tool, options = options }) then return 0 end
    return options.cost >= 0 and options.cost or tool:ammo_required()
  end,
}

return uses
