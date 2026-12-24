-- What the `read` functions of item uses share.

local options = {}

---@param given table
---@param option { name: string, kind: type }
---@return any
local take = function(given, option)
  local value = given[option.name]
  if value ~= nil and type(value) ~= option.kind then
    error(("`%s` must be a %s"):format(option.name, option.kind), 0)
  end
  return value
end

---Takes the options that have a default, and refuses a value of another type than the default has.
---@param given table
---@param defaults table<string, any>
---@return table<string, any>
options.with_defaults = function(given, defaults)
  local taken = {}
  for name, default in pairs(defaults) do
    local value = take(given, { name = name, kind = type(default) })
    if value == nil then value = default end
    taken[name] = value
  end
  return taken
end

---Takes a text that the JSON must give.
---@param given table
---@param name string
---@return string
options.required_text = function(given, name)
  local value = take(given, { name = name, kind = "string" })
  if value == nil then error(("`%s` is missing"):format(name), 0) end
  return value
end

return options
