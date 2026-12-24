-- Menus that the item uses share.

local common = require("lua/examine_common")

local menus = {}

---Lets the player pick one of some texts. Returns its number, or nil if the player cancels.
---@param title string
---@param labels string[]
---@return integer?
menus.pick = function(title, labels)
  local menu = UiList.new()
  menu:text(title)
  for index, label in ipairs(labels) do
    menu:add(index, label)
  end
  local choice = menu:query()
  return choice > 0 and choice or nil
end

---@class MenuAction
---@field text string
---@field hotkey string? The menu picks one if left out.
---@field enable boolean? Defaults to true.
---@field reason string? Why it is disabled.
---@field run (fun(): integer)? Returns how many charges it takes.

---Lets the player pick an action and runs it. Returns what it returns, or 0 if the player cancels.
---@param actions MenuAction[]
---@param opts { text: string, title: string? }
---@return integer
menus.run = function(actions, opts)
  local menu = UiList.new()
  menu:text(opts.text)
  if opts.title then menu:title(opts.title) end
  local has_reasons = false
  for index, action in ipairs(actions) do
    common.add_choice(menu, action)
    if action.reason and action.reason ~= "" then
      assert(menu.entries[index]).desc = action.reason
      has_reasons = true
    end
  end
  menu:desc_enabled(has_reasons)
  menu:hilight_disabled(has_reasons)
  local action = actions[menu:query() + 1]
  return action and action.run and action.run() or 0
end

return menus
