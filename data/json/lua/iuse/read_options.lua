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

---Like with_defaults for uses where every numeric option takes whole units.
---@param given table
---@param defaults table<string, any>
options.with_integer_defaults = function(given, defaults)
  local opts = options.with_defaults(given, defaults)
  for key, value in pairs(opts) do
    if type(value) == "number" and math.type(value) ~= "integer" then error(("`%s` must be an integer"):format(key), 0) end
  end
  return opts
end

---Takes a list or an object that may be missing.
---@param given table
---@param name string
---@return table
options.optional_table = function(given, name) return take(given, { name = name, kind = "table" }) or {} end

---@class NamedAmount
---@field id string
---@field amount integer

---Takes an object such as `{ "fire": 1 }` as a list, in the order of the names.
---@param given table
---@param name string
---@return NamedAmount[]
options.amounts = function(given, name)
  local amounts = {} ---@type NamedAmount[]
  for id, amount in pairs(options.optional_table(given, name)) do
    if type(amount) ~= "number" then error(("`%s` must give a number for `%s`"):format(name, id), 0) end
    table.insert(amounts, { id = id, amount = amount })
  end
  table.sort(amounts, function(a, b) return a.id < b.id end)
  return amounts
end

---@class EffectOption
---@field type EffectTypeId
---@field duration TimeDuration
---@field part BodyPartTypeId?
---@field permanent boolean Old. The type of an effect says so now.

---@type table<string, boolean>
local known_in_effect = { id = true, duration = true, bp = true, permanent = true }

---@param duration string|integer A plain number is in turns.
---@return TimeDuration
local read_duration = function(duration)
  if type(duration) == "string" then return TimeDuration.parse(duration) end
  return TimeDuration.from_turns(duration)
end

---Takes `effects`, a list of objects with `id` and optionally `duration` and `bp`.
---@param given table
---@return EffectOption[]
options.effects = function(given)
  local effects = {} ---@type EffectOption[]
  for _, effect in ipairs(options.optional_table(given, "effects")) do
    for name in pairs(effect) do
      if not known_in_effect[name] and not name:find("^//") then
        gdebug.debugmsg(("effects have no option `%s`"):format(name))
      end
    end
    local part = (take(effect, { name = "bp", kind = "string" }) or "num_bp"):lower()
    local permanent = take(effect, { name = "permanent", kind = "boolean" }) or false
    if permanent then
      gdebug.debugmsg("Effect permanence has been moved to effect_type.  Set permanence there.")
    end
    table.insert(effects, {
      type = EffectTypeId.new(options.required_text(effect, "id")),
      duration = read_duration(effect.duration or 0),
      part = part ~= "num_bp" and BodyPartTypeId.new(part) or nil,
      permanent = permanent,
    })
  end
  return effects
end

---What is wrong with these effects, once all JSON is loaded.
---@param effects EffectOption[]
---@return string?
options.check_effects = function(effects)
  for _, effect in ipairs(effects) do
    if effect.part and not effect.part:is_valid() then
      return ("no body part `%s`"):format(effect.part:str())
    end
  end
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
