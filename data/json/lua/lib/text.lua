-- Texts that scripts share.

local text_lib = {}

---Puts values into a text. The text may number its places, such as `%1$s` or `%2$.3f`, which a translation can
---reorder.
---@param text string
---@param ... string|number
---@return string
function text_lib.fill(text, ...)
  if not text:find("%%%d%$") then return string.format(text, ...) end
  local values = { ... }
  return (
    text:gsub(
      "%%(%d)%$([%d%.]*%a)",
      function(index, format) return string.format("%" .. format, values[tonumber(index) or 0]) end
    )
  )
end

return text_lib
