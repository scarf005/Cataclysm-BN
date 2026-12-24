-- For tests/mcp/lua_use_options_test.cpp. Each function notes the options that it got.

-- What the functions note for the test.
local seen = _G.test_use_options or { reads = 0 }
_G.test_use_options = seen

---@class TestUseOptions
---@field duration TimeDuration
---@field weight Mass
---@field note string
---@field targets string[]
---@field label string?

---@param what string
---@param options TestUseOptions
local note = function(what, options)
  seen.ran = ("%s:%s:%d s:%d kg:%d"):format(
    what,
    options.note,
    options.duration:to_seconds(),
    options.weight:to_kilogram(),
    #options.targets
  )
end

---@type IuseFunctionTable
return {
  read = function(options)
    seen.reads = seen.reads + 1
    ---@type TestUseOptions
    return {
      duration = TimeDuration.parse(options.duration or "1 minute"),
      weight = Mass.parse(options.weight or "2 kg"),
      note = options.note or "default",
      targets = options.targets or {},
      label = options.label,
    }
  end,
  get_name = function(params) return params.options.label end,
  use = function(params)
    note("use", params.options)
    return 0
  end,
  on_tick = function(params) note("tick", params.options) end,
  can_use = function(params)
    note("can_use", params.options)
    return params.options.note ~= "refused", "not with this note"
  end,
  info = function(params)
    ---@type TestUseOptions
    local options = params.options
    return {
      { text = "Note: " .. options.note },
      { category = "TOOL", text = "Seconds: ", value = options.duration:to_seconds(), lower_is_better = true },
    }
  end,
}
