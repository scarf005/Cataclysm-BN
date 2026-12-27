-- Recipe and batch menus for both kinds of multicooker, and the jobs kept in furniture variables.

local duration_of_minute = 60
local moves_per_second = 100

local job_vars = { "RESULT", "ACTIVE", "STARTTIME", "COOKTIME", "BATCHCOUNT", "RECIPE", "PAID_PER_MIN" }

---@class CookingJob
---@field pos TripointBubMs Where the multicooker is.
---@field recipe RecipeId
---@field batch integer

---@class CookingCost
---@field seconds integer
---@field charges integer

---@param pos TripointBubMs
---@return DistributionGrid
local grid_at = function(pos)
  return gapi.get_distribution_grid_tracker():grid_at(gapi.bub_to_abs(pos))
end

---@return integer
local now = function() return gapi.current_turn():to_turn() end

---@param pos TripointBubMs
---@param key string
---@return number
local number_var = function(pos, key)
  return tonumber(gapi.get_map():get_furn_var_at(pos, key)) or 0
end

---How long a job takes, and the energy that the grid gives for it.
---@param job CookingJob
---@return CookingCost
local job_cost = function(job)
  local pos = job.pos
  local speed = tonumber(gapi.get_map():get_furn_var_at(pos, "CRAFTSPEEDMULT")) or 1
  local seconds = math.floor(job.recipe:obj():batch_moves(job.batch) * speed / moves_per_second)
  local energy = number_var(pos, "CHARGE_START")
    + seconds / duration_of_minute * number_var(pos, "CHARGE_PER_MIN")
  return { seconds = seconds, charges = math.ceil(energy) }
end

---Takes the energy for a whole job and starts it. Returns false if the grid has too little.
---@param job CookingJob
---@return boolean
local start_job = function(job)
  local pos = job.pos
  local cost = job_cost(job)
  local grid = grid_at(pos)
  if grid:get_resource() < cost.charges then return false end
  grid:mod_resource(-cost.charges)

  local recipe = job.recipe:obj()
  local vars = {
    ACTIVE = "true",
    RECIPE = job.recipe:str(),
    RESULT = recipe:result():str(),
    STARTTIME = tostring(now()),
    COOKTIME = tostring(cost.seconds),
    BATCHCOUNT = tostring(recipe:makes_amount() * job.batch),
    PAID_PER_MIN = tostring(number_var(pos, "CHARGE_PER_MIN")),
  }
  for key, value in pairs(vars) do
    gapi.get_map():set_furn_var_at(pos, key, value)
  end
  return true
end

---Seconds until the job is done. Not above 0 if it is.
---@param pos TripointBubMs
---@return number
local seconds_left = function(pos)
  return number_var(pos, "STARTTIME") + number_var(pos, "COOKTIME") - now()
end

---Ends a job. The grid gets back what was paid for the minutes that are left.
---@param pos TripointBubMs
local end_job = function(pos)
  local left = seconds_left(pos)
  if left > 0 then
    grid_at(pos):mod_resource(math.floor(left / duration_of_minute * number_var(pos, "PAID_PER_MIN")))
  end
  for _, key in ipairs(job_vars) do
    gapi.get_map():erase_furn_var_at(pos, key)
  end
end

local maximum_batches = 50
-- What a menu returns if it has no entries.
local menu_without_entries = -1024

---Lets the player choose a recipe and how many batches of it to cook.
---@param opts { user: Character, pos: TripointBubMs, inventory: Inventory, categories: table<string, boolean>, recipes: table<string, boolean>, cost: fun(job: CookingJob, preview: boolean): number }
---@return CookingJob?
local choose_job = function(opts)
  local user, pos = opts.user, opts.pos
  local recipes = {} ---@type RecipeId[]
  for _, recipe in ipairs(gapi.get_learned_recipes()) do
    if opts.categories[recipe:obj().subcategory] or opts.recipes[recipe:str()] then recipes[#recipes + 1] = recipe end
  end
  ---@param entry { menu: UiList, job: CookingJob, text: string, name: string|integer, preview: boolean? }
  local add_job = function(entry)
    local job = entry.job
    local cost = opts.cost(job, entry.preview or false)
    entry.menu:add_choice({
      text = string.format(entry.text, entry.name, cost),
      enable = gapi.can_make_recipe({ recipe = job.recipe, inventory = opts.inventory, batch = job.batch }),
    })
  end

  local dishes = UiList.new()
  dishes:text(locale.gettext("Choose desired recipe:"))
  for _, recipe in ipairs(recipes) do
    add_job({
      menu = dishes,
      preview = true,
      job = { pos = pos, recipe = recipe, batch = 1 },
      text = locale.gettext("%s (%1.f charges)"),
      name = recipe:obj():result_name(false),
    })
  end
  local choice = dishes:query()
  if choice == menu_without_entries and user:is_avatar() then
    local text = locale.gettext("You don't know of anything you could craft with this.")
    gapi.add_msg(MsgType.warning, text)
  end
  local recipe = recipes[choice + 1]
  if not recipe then return nil end

  local batches = UiList.new()
  batches:text(locale.gettext("Choose batch count:"))
  for batch = 1, maximum_batches do
    add_job({
      menu = batches,
      job = { pos = pos, recipe = recipe, batch = batch },
      text = locale.gettext("%s batches (%1.f charges)"),
      name = batch,
    })
  end
  local batch = batches:query() + 1
  if batch < 1 then return nil end
  return { pos = pos, recipe = recipe, batch = batch }
end

return {
  choose_job = choose_job,
  grid_at = grid_at,
  number_var = number_var,
  job_cost = job_cost,
  start_job = start_job,
  seconds_left = seconds_left,
  end_job = end_job,
}
