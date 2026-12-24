-- Menus whose entries carry what they do.

local add_choice = require("lua/examine_common").add_choice

---@class ExamineMenuEntry
---@field text string
---@field hotkey string?
---@field enable boolean?
---@field desc string?
---@field run fun()

---Shows a menu and does what the player chooses. Returns false if they cancel.
---@param text string
---@param entries ExamineMenuEntry[]
---@return boolean
local run_menu = function(text, entries)
  local menu = UiList.new()
  menu:text(text)
  for i, entry in ipairs(entries) do
    add_choice(menu, { text = entry.text, hotkey = entry.hotkey, enable = entry.enable })
    if entry.desc then
      menu:desc_enabled(true)
      assert(menu.entries[i]).desc = entry.desc
    end
  end
  local index = menu:query() + 1
  for i, entry in ipairs(entries) do
    if i == index then
      entry.run()
      return true
    end
  end
  return false
end

---Lets the player choose one of these texts. Returns its place, counted from 1, or nil if they cancel.
---@param text string
---@param choices string[]
---@return integer?
local pick = function(text, choices)
  local menu = UiList.new()
  menu:text(text)
  for _, choice in ipairs(choices) do
    add_choice(menu, { text = choice })
  end
  local index = menu:query() + 1
  return choices[index] and index or nil
end

return { run_menu = run_menu, pick = pick }
