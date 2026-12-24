-- Butchery: the menu that picks a method, the time each method takes, what comes off the corpse, and
-- what the butcher makes of it. NPCs and zone work start the same activities.
--
-- An activity has a list of corpses. While `index` is not 0 it has yet to choose the next one, and
-- `on_finish` then checks that corpse and gives the activity its time. The `on_finish` after that
-- does the work.

local common = require("lua/activities/common")
local one_in = common.one_in
local pick = common.pick
local rng_float = common.rng_float
local round = common.round
local truncate = common.truncate

local fault_nonsterile = FaultId.new("fault_bionic_nonsterile")
local flag_bionic_faulty = JsonFlagId.new("BIONIC_FAULTY")
local flag_bled = JsonFlagId.new("BLED")
local flag_butcher_rack = JsonFlagId.new("BUTCHER_RACK")
local flag_butchery_rope = JsonFlagId.new("BUTCHERY_ROPE")
local flag_dressed = JsonFlagId.new("FIELD_DRESS")
local flag_dressed_badly = JsonFlagId.new("FIELD_DRESS_FAILED")
local flag_flat_surface = JsonFlagId.new("FLAT_SURFACE")
local flag_gibbed = JsonFlagId.new("GIBBED")
local flag_quartered = JsonFlagId.new("QUARTERED")
local flag_skinned = JsonFlagId.new("SKINNED")
local item_burnt_out_bionic = ItypeId.new("burnt_out_bionic")
local morale_butcher = MoraleTypeDataId.new("morale_butcher")
local quality_butcher = QualityId.new("BUTCHER")
local quality_cut_fine = QualityId.new("CUT_FINE")
local skill_electronics = SkillId.new("electronics")
local skill_firstaid = SkillId.new("firstaid")
local skill_survival = SkillId.new("survival")
local species_human = SpeciesTypeId.new("HUMAN")
local species_zombie = SpeciesTypeId.new("ZOMBIE")

-- Traits that let a character cut up people without a second thought.
local traits_callous = {
  JsonTraitFlagId.new("CANNIBAL"),
  JsonTraitFlagId.new("PSYCHOPATH"),
  JsonTraitFlagId.new("SAPIOVORE"),
}

local max_skill = 10

-- Moves to cut up a corpse, by its size.
---@type table<integer, integer>
local moves_by_size = {
  [MonsterSize.TINY] = 15000,
  [MonsterSize.SMALL] = 30000,
  [MonsterSize.MEDIUM] = 45000,
  [MonsterSize.LARGE] = 60000,
  [MonsterSize.HUGE] = 180000,
}

-- The share of each yield that is left, by the damage level of the corpse: damaged, mangled, pulped.
local yield_left = {
  [2] = { offal = 0.75, skin = 0.75, flesh = 0.9 },
  [3] = { offal = 0, skin = 0.5, bone = 0.9, flesh = 0.75 },
  [4] = { offal = 0, skin = 0, bone = 0.75, flesh = 0.5 },
}

---@class Butchery
---@field params LuaActivityCallbackParams
---@field user Character
---@field method string @id of the activity
---@field corpse Item
---@field kind MonsterTypeRaw
---@field size integer
---@field skill integer
---@field tool integer @level of the best tool

---@param item Item
---@return boolean
local is_dressed = function(item) return item:has_flag(flag_dressed) or item:has_flag(flag_dressed_badly) end

---@param kind MonsterTypeRaw
---@param type string
---@return boolean
local gives = function(kind, type)
  for _, entry in ipairs(kind:get_harvest()) do
    if entry.type == type then return true end
  end
  return false
end

---@param method string
---@return QualityId
local quality_for = function(method) return method == "ACT_DISSECT" and quality_cut_fine or quality_butcher end

---Moves that a method takes on a corpse.
---@param corpse Item
---@param method string
---@return integer
local moves_to_cut = function(corpse, method)
  local moves = moves_by_size[corpse:get_mtype():obj().size]
  if method == "ACT_BUTCHER_FULL" then
    local clean = corpse:has_flag(flag_dressed) and not corpse:has_flag(flag_dressed_badly)
    moves = moves * (clean and 4 or 6)
  elseif method == "ACT_QUARTER" then
    moves = math.max(1000, moves // 4)
  elseif method == "ACT_DISMEMBER" then
    moves = math.max(400, moves // 10)
  elseif method == "ACT_DISSECT" then
    moves = moves * 4
  end
  if corpse:has_flag(flag_quartered) then moves = moves // 4 end
  return moves
end

---@param level integer? @fine cutting of the best tool
---@return string?
local judge_scalpel = function(level)
  if level == 1 then return locale.gettext("You could use a better tool, but this will do.") end
  if level == 2 then return locale.gettext("This tool is great, but you still would like a scalpel.") end
  if level == 3 then return locale.gettext("You dissect the corpse with a trusty scalpel.") end
  if level == 5 then
    return locale.gettext("You dissect the corpse with a sophisticated system of surgical grade scalpels.")
  end
end

---What a full butchery of a big corpse lacks.
---@param user Character
---@return string[]
local missing_workshop = function(user)
  local missing = {}
  local map = gapi.get_map()
  local pos = user:get_pos_ms()
  local inventory = user:crafting_inventory()
  local has_rack = map:find_flag_near({ pos = pos, flag = "BUTCHER_EQ" }) ~= nil
    or inventory:has_item_with_flag(flag_butcher_rack)
  if not has_rack then
    if not inventory:has_item_with_flag(flag_butchery_rope) then
      missing[#missing + 1] = locale.gettext(
        "To perform a full butchery on a corpse this big, you need either a butchering rack, a nearby hanging meathook, or both a long rope in your inventory and a nearby tree to hang the corpse from."
      )
    elseif not map:find_flag_near({ pos = pos, flag = "TREE" }) then
      missing[#missing + 1] = locale.gettext(
        "You need to suspend this corpse to butcher it.  While you have a rope to lift the corpse, there is no tree nearby to hang it from."
      )
    end
  end
  if not map:has_table_near(pos) and not inventory:has_item_with_flag(flag_flat_surface) then
    missing[#missing + 1] = locale.gettext(
      "To perform a full butchery on a corpse this big, you need a table nearby or something else with a flat surface.  A leather tarp spread out on the ground could suffice."
    )
  end
  return missing
end

---Why this corpse is not fit for a method.
---@param corpse Item
---@param method string
---@return string[]
local unfit_reasons = function(corpse, method)
  local reasons = {}
  local kind = corpse:get_mtype():obj()
  local quartered = corpse:has_flag(flag_quartered)
  if method == "ACT_DISSECT" then
    if quartered or corpse:has_flag(flag_dressed_badly) then
      reasons[1] = locale.gettext("It would be futile to search for implants inside this badly damaged corpse.")
    end
  elseif method == "ACT_FIELD_DRESS" then
    if is_dressed(corpse) then reasons[1] = locale.gettext("This corpse is already field dressed.") end
  elseif method == "ACT_SKIN" then
    if corpse:has_flag(flag_skinned) then reasons[1] = locale.gettext("This corpse is already skinned.") end
  elseif method == "ACT_QUARTER" then
    if kind.size == MonsterSize.TINY then
      reasons[#reasons + 1] = locale.gettext("This corpse is too small to quarter without damaging.")
    end
    if quartered then reasons[#reasons + 1] = locale.gettext("This is already quartered.") end
    if not is_dressed(corpse) and gives(kind, "offal") then
      reasons[#reasons + 1] = locale.gettext("You need to perform field dressing before quartering.")
    end
  elseif method == "ACT_BLEED" then
    if corpse:has_flag(flag_bled) then reasons[#reasons + 1] = locale.gettext("This has already been bled.") end
    if is_dressed(corpse) and gives(kind, "offal") then
      reasons[#reasons + 1] = locale.gettext("Field dressed corpses no longer have blood.")
    end
    if quartered then reasons[#reasons + 1] = locale.gettext("Quartered corpses no longer have blood.") end
  end
  return reasons
end

---@param user Character
---@param kind MonsterTypeRaw
---@return boolean
local is_taboo = function(user, kind)
  local is_human = kind.id:is_null() or (kind:in_species(species_human) and not kind:in_species(species_zombie))
  if not is_human then return false end
  for _, trait in ipairs(traits_callous) do
    if user:has_trait_flag(trait) then return false end
  end
  return true
end

---@class ButcheryPlan
---@field verdict "yes"|"ask"|"not_this"|"never"
---@field problems string[]
---@field info string?

---Whether a character can work on a corpse with a method, and what speaks against it.
---@param opts { user: Character, corpse: Item, method: string }
---@return ButcheryPlan
local consider = function(opts)
  local user = opts.user
  local kind = opts.corpse:get_mtype():obj()
  local dissects = opts.method == "ACT_DISSECT"
  local tool = user:best_quality(quality_for(opts.method))
  ---@type ButcheryPlan
  local plan = { verdict = "yes", problems = {}, info = dissects and judge_scalpel(tool) or nil }
  ---@param reasons string[]
  ---@return boolean
  local object = function(reasons)
    for _, reason in ipairs(reasons) do
      plan.problems[#plan.problems + 1] = reason
    end
    return #reasons > 0
  end

  if
    not tool
    and object({
      dissects and locale.gettext("None of your tools are sharp and precise enough to do that.")
        or locale.gettext("None of your cutting tools are suitable for butchering."),
    })
  then
    plan.verdict = "never"
  end
  local is_big = kind.size >= MonsterSize.MEDIUM
  local lacks_workshop = opts.method == "ACT_BUTCHER_FULL" and is_big and object(missing_workshop(user))
  local is_unfit = object(unfit_reasons(opts.corpse, opts.method))
  if plan.verdict == "yes" and (lacks_workshop or is_unfit) then plan.verdict = "not_this" end
  if
    is_taboo(user, kind)
    and object({ locale.gettext("Would you dare desecrate the mortal remains of a fellow human being?") })
    and plan.verdict == "yes"
  then
    plan.verdict = "ask"
  end
  return plan
end

---Lets the avatar decide on a human corpse, and lets it weigh on whoever cuts it.
---@param user Character
---@return boolean
local dares = function(user)
  if user:is_avatar() then
    if
      not gapi.query_yn(locale.gettext("Would you dare desecrate the mortal remains of a fellow human being?"))
    then
      user:add_msg({ type = MsgType.good, player = locale.gettext("It needs a coffin, not a knife.") })
      return false
    end
    user:add_msg({
      type = MsgType.bad,
      player = pick({
        locale.gettext("You clench your teeth at the prospect of this gruesome job."),
        locale.gettext("This will haunt you in your dreams."),
        locale.gettext("You try to look away, but this gruesome image will stay on your mind for some time."),
      }),
    })
  end
  user:add_morale(morale_butcher, -50, 0, TimeDuration.from_days(2), TimeDuration.from_hours(3), false, nil)
  return true
end

---Checks the next corpse and starts to work on it, or leaves it out.
---@param params LuaActivityCallbackParams
---@param corpse Item
---@return boolean @whether the activity goes on
local start_corpse = function(params, corpse)
  local user = params.user
  local activity = params.activity
  local method = activity:id_str()
  local plan = consider({ user = user, corpse = corpse, method = method })
  if plan.verdict == "ask" and not dares(user) then
    activity:drop_last_target()
    return true
  end
  for _, problem in ipairs(plan.problems) do
    user:add_msg({ type = MsgType.bad, player = problem })
  end
  if #plan.problems == 0 and plan.info then user:add_msg({ type = MsgType.info, player = plan.info }) end
  if plan.verdict == "never" then return false end
  if plan.verdict == "not_this" then
    activity:drop_last_target()
    return true
  end
  activity:plan_work(user, moves_to_cut(corpse, method))
  activity.index = 0
  return true
end

---How well the butcher does this time. Skill raises it, and dexterity can either way.
---@param work Butchery
---@return integer
local roll_butchery = function(work)
  local roll = work.skill + rng_float(0, work.user:get_dex() - 8) / 4
  if work.tool < 0 then roll = roll - rng_float(0, -work.tool / 5) end
  return round(roll)
end

---The share of a yield that the skill and tool of the butcher save.
---@param work Butchery
---@return number
local yield_share = function(work)
  return 0.5 * work.skill / 10 + 0.3 * (math.max(work.tool, -50) + 50) / 100 + 0.2 * work.user.dex_cur / 20
end

---@param opts { work: Butchery, type: FieldTypeId?, trails: boolean }
local splatter = function(opts)
  local work = opts.work
  if not opts.type then return end
  local size = work.size
  gapi.get_map():splatter({
    pos = work.user:get_pos_ms(),
    type = opts.type,
    amount = gapi.rng(size + 2, (size + 1) * 2),
    trails = opts.trails and size or 0,
    radius = size + 1,
  })
end

---@param work Butchery
local make_mess = function(work)
  splatter({ work = work, type = work.kind:get_gib_type(), trails = true })
  splatter({ work = work, type = work.kind:get_blood_type(), trails = true })
end

---Weight that the corpse has left to give.
---@param work Butchery
---@return integer
local weigh_corpse = function(work)
  local corpse = work.corpse
  local weight = work.kind.weight:to_gram()
  weight = weight + round(weight * rng_float(-0.1, 0.1))
  if corpse:has_flag(flag_quartered) then weight = truncate(weight * 0.95) end
  if corpse:has_flag(flag_gibbed) then
    weight = round(0.85 * weight)
    if work.method ~= "ACT_FIELD_DRESS" then
      work.user:add_msg({
        type = MsgType.bad,
        player = locale.gettext("You salvage what you can from the corpse, but it is badly damaged."),
      })
    end
  end
  if corpse:has_flag(flag_skinned) then weight = round(0.85 * weight) end
  if corpse:has_flag(flag_bled) then weight = round(0.9 * weight) end
  return weight
end

---Tells a butcher without a scalpel what was in the corpse. The implant is lost unless it was left in.
---@param work Butchery
---@param entry HarvestEntry
local miss_implant = function(work, entry)
  local item = entry:get_item()
  local is_implant = not item or item:obj():slot_bionic() ~= nil
  local dresses = work.method == "ACT_FIELD_DRESS"
  if not is_implant and not one_in(3) then return end
  local text
  if dresses then
    text = is_implant
        and locale.gettext(
          "You notice there are implants in this corpse, that careful dissection might preserve."
        )
      or locale.gettext(
        "You notice something embedded in the corpse, perhaps harvestable via careful dissection."
      )
  elseif is_implant then
    text = pick({
      locale.gettext(
        "Your butchering tool encounters something implanted in this corpse, but your rough cuts destroy it."
      ),
      locale.gettext("You find traces of implants in the body, but you care only for the flesh."),
      locale.gettext(
        "You found some implants in the body, but harvesting them would require more surgical approach."
      ),
    })
  else
    text = locale.gettext(
      "Your butchering tool destroys something.  Perhaps a more surgical approach would allow harvesting it."
    )
  end
  work.user:add_msg({ type = MsgType.bad, player = text })
end

---Whether earlier work has already taken this from the corpse. Blood is only for those who bleed it.
---@param work Butchery
---@param type string
---@return boolean
local is_taken = function(work, type)
  local corpse = work.corpse
  local opened = is_dressed(corpse) or corpse:has_flag(flag_quartered)
  if type == "skin" then return corpse:has_flag(flag_skinned) end
  if type == "offal" then return opened end
  if type == "blood" then return opened or corpse:has_flag(flag_bled) or work.method ~= "ACT_BLEED" end
  return false
end

---What a method makes of a yield. Nil if the method does not touch it at all.
---@param yield { work: Butchery, type: string, amount: integer }
---@return integer?
local apply_method = function(yield)
  local work = yield.work
  local method, type, amount = work.method, yield.type, yield.amount
  local corpse = work.corpse
  if method == "ACT_BUTCHER" then
    if type == "flesh" then
      amount = amount // 4
    elseif type == "bone" or (type == "skin" and work.size >= MonsterSize.MEDIUM) then
      amount = amount // 2
    elseif type == "offal" then
      amount = amount // 5
    else
      return nil
    end
  elseif method == "ACT_DISMEMBER" then
    if type ~= "flesh" then return nil end
    amount = amount // 6
  elseif method == "ACT_FIELD_DRESS" then
    if type == "flesh" or type == "skin" then return nil end
    if type == "bone" then amount = gapi.rng(0, amount // 2) end
  elseif method == "ACT_SKIN" then
    if type ~= "skin" then return nil end
    if corpse:has_flag(flag_dressed_badly) then amount = gapi.rng(0, amount) end
  elseif method == "ACT_BLEED" then
    if type ~= "blood" then return nil end
  end

  if method == "ACT_BUTCHER" or method == "ACT_BUTCHER_FULL" then
    -- Field dressing has removed the innards, and the bones of limbs without meat.
    for _, flag in ipairs({ flag_dressed, flag_dressed_badly }) do
      if corpse:has_flag(flag) then
        if type == "offal" then return nil end
        if type == "bone" then amount = amount // 2 + gapi.rng(amount // 2, amount) end
      end
    end
    if corpse:has_flag(flag_dressed_badly) and (type == "flesh" or type == "skin") then
      amount = gapi.rng(0, amount)
    end
  end
  -- Quartering ruins the skin.
  if corpse:has_flag(flag_quartered) then amount = type == "skin" and 0 or amount // 4 end
  return amount
end

---How much one harvest entry gives: a weight in grams if it has a mass ratio, else a number of items.
---@param opts { work: Butchery, entry: HarvestEntry, weight: integer }
---@return integer
local roll_yield = function(opts)
  local work, entry = opts.work, opts.entry
  local skill = roll_butchery(work)
  local left = (yield_left[work.corpse:get_damage_level(4)] or {})[entry.type] or 1
  if entry.mass_ratio ~= 0 then return round(round(entry.mass_ratio * opts.weight) * left) end
  if entry.type == "bionic" or entry.type == "bionic_group" then return 0 end
  local lowest = entry:base_min() + skill * entry:scale_min()
  local highest = entry:base_max() + skill * entry:scale_max()
  local count = math.min(entry.max, round(rng_float(lowest, highest)))
  return math.max(round(count * left), truncate(entry:base_min()))
end

---Whether the butcher works for a zone, which has to find the results again.
---@param user Character
---@return boolean
local works_for_zone = function(user)
  local waiting = user:get_backlog_activity()
  local id = waiting and waiting:str()
  return id == "ACT_MULTIPLE_BUTCHER" or id == "ACT_MULTIPLE_DISSECT"
end

---Takes one kind of yield off the corpse. Returns whether the butcher learned from it.
---@param opts { work: Butchery, entry: HarvestEntry, weight: integer }
---@return boolean
local take_yield = function(opts)
  local work, entry = opts.work, opts.entry
  local user, corpse = work.user, work.corpse
  local is_bionic = entry.type == "bionic" or entry.type == "bionic_group"
  if is_bionic and work.method ~= "ACT_DISSECT" then
    local method = work.method
    if method == "ACT_FIELD_DRESS" or method == "ACT_BUTCHER" or method == "ACT_BUTCHER_FULL" or method == "ACT_DISMEMBER" then
      miss_implant(work, entry)
    end
    return false
  end

  local rolled = roll_yield(opts)
  if corpse:has_flag(flag_gibbed) and (entry.type == "flesh" or entry.type == "bone") then rolled = rolled // 2 end
  local taken = is_taken(work, entry.type)
  local amount = apply_method({ work = work, type = entry.type, amount = taken and 0 or rolled })
  if not amount then return false end
  local id = entry:get_item()
  if is_bionic or not id then return true end

  local kind = id:obj()
  local is_liquid = kind.phase == Phase.liquid
  if entry.mass_ratio ~= 0 then
    local grams = truncate(amount * yield_share(work))
    grams = math.min(grams, truncate(work.kind.weight:to_gram() * entry.mass_ratio))
    amount = truncate(math.ceil(grams / kind.weight:to_gram()))
  end
  if amount <= 0 then
    if not taken then
      user:add_msg({ type = MsgType.bad, player = string.format(locale.gettext("You fail to harvest: %s"), kind:get_name(1)) })
    end
    return false
  end
  user:drop_new_items({
    type = id,
    count = amount,
    rot = corpse:get_rot(),
    flags = entry.flags,
    faults = entry.faults,
    mtype = work.kind.id,
    vars = not is_liquid and works_for_zone(user) and { activity_var = user.name } or nil,
    pour = work.method == "ACT_BLEED",
  })
  user:add_msg({ type = MsgType.good, player = string.format(locale.gettext("You harvest: %s"), kind:get_name(amount)) })
  return true
end

---Takes everything off the corpse that the method can give.
---@param work Butchery
local harvest = function(work)
  work.user:add_msg({ player = work.kind:get_harvest_message() })
  local weight = weigh_corpse(work)
  ---@type integer
  local practice = 4 + roll_butchery(work)
  for _, entry in ipairs(work.kind:get_harvest()) do
    if take_yield({ work = work, entry = entry, weight = weight }) then practice = practice + 1 end
  end
  if work.method ~= "ACT_DISSECT" then
    local cap = math.max(work.size - MonsterSize.MEDIUM, 0) + 4
    work.user:practice(skill_survival, math.max(0, practice), cap, false)
  end
end

---Takes the implants and hidden items out of a corpse, or wrecks them.
---@param work Butchery
local extract_implants = function(work)
  local user = work.user
  -- Each point of skill and tool is a chance of 10%, and damage of the corpse takes some away.
  local roll = math.max(1, roll_butchery(work) - work.corpse:get_damage_level(4))
  local insides = work.corpse:take_insides()
  for _, found in ipairs(insides) do
    local succeeds = gapi.x_in_y(roll, 10)
    if found:is_bionic() then
      if succeeds or found:get_type() == item_burnt_out_bionic then
        if found:has_flag(flag_bionic_faulty) then
          found:convert(item_burnt_out_bionic)
          found:remove_fault(fault_nonsterile)
        end
        user:add_msg({
          type = MsgType.good,
          player = string.format(locale.gettext("You discover: %s!"), found:tname(1, true, 0)),
        })
      else
        found:convert(item_burnt_out_bionic)
        found:remove_fault(fault_nonsterile)
        user:add_msg_player_or_npc(
          MsgType.bad,
          locale.gettext("Your imprecise surgery damaged a bionic, producing a burnt-out bionic."),
          locale.gettext("<npcname> damages a bionic during dissection.")
        )
      end
      user:put_down(found)
    elseif succeeds then
      -- Other things that a corpse can hold need no sterile hands.
      found:remove_fault(fault_nonsterile)
      user:add_msg({
        type = MsgType.good,
        player = string.format(locale.gettext("You discover: %s!"), found:tname(1, true, 0)),
      })
      user:put_down(found)
    else
      user:add_msg_player_or_npc(
        MsgType.bad,
        locale.gettext("Your imprecise surgery destroyed something."),
        locale.gettext("<npcname> destroyed something during dissection.")
      )
    end
  end

  -- Bigger corpses that hold more teach more.
  local size = work.size
  local count = #insides
  local cap = math.min(max_skill, size + count * 2 + 1)
  ---@type integer
  local by_size = size > MonsterSize.MEDIUM and size * size or 8
  ---@type integer
  local by_time = moves_by_size[size] // 100 // 150 + 1
  user:practice(skill_firstaid, (by_size + 1) * by_time * (count * count // 2 + 1), cap, false)
end

---Says how the work went, and marks the corpse if the method leaves one. Returns whether it does.
---@type table<string, fun(work: Butchery): boolean>
local endings = {}

---@param work Butchery
---@param text string
local tell_end = function(work, text) work.user:add_msg({ type = MsgType.good, player = string.format(text, work.corpse:tname(1, true, 0)) }) end

endings.ACT_BUTCHER = function(work)
  tell_end(work, locale.gettext("You apply few quick cuts to the %s and leave what's left of it for scavengers."))
  return false
end

endings.ACT_BUTCHER_FULL = function(work)
  tell_end(work, locale.gettext("You finish butchering the %s."))
  return false
end

endings.ACT_DISSECT = function(work)
  tell_end(work, locale.gettext("You finish dissecting the %s."))
  return false
end

endings.ACT_DISMEMBER = function(work)
  tell_end(
    work,
    pick({
      locale.gettext("You hack the %s apart."),
      locale.gettext("You lop the limbs off the %s."),
      locale.gettext("You cleave the %s into pieces."),
    })
  )
  return false
end

endings.ACT_FIELD_DRESS = function(work)
  local user, corpse = work.user, work.corpse
  if roll_butchery(work) < 0 then
    user:add_msg({
      type = MsgType.warning,
      player = pick({
        locale.gettext(
          "You unskillfully hack up the corpse and chop off some excess body parts.  You're left wondering how you did so poorly."
        ),
        locale.gettext(
          "Your unskilled hands slip and damage the corpse.  You still hope it's not a total waste though."
        ),
        locale.gettext("You did something wrong and hacked the corpse badly.  Maybe it's still recoverable."),
      }),
    })
    corpse:set_flag(flag_dressed_badly)
  else
    user:add_msg({
      type = MsgType.good,
      player = pick({
        string.format(locale.gettext("You field dress the %s."), work.kind:nname(1)),
        locale.gettext(
          "You slice the corpse's belly and remove intestines and organs, until you're confident that it will not rot from inside."
        ),
        locale.gettext("You remove guts and excess parts, preparing the corpse for later use."),
      }),
    })
    corpse:set_flag(flag_dressed)
  end
  make_mess(work)
  return true
end

endings.ACT_BLEED = function(work)
  work.user:add_msg({ type = MsgType.good, player = string.format(locale.gettext("You bleed the %s."), work.kind:nname(1)) })
  work.corpse:set_flag(flag_bled)
  return true
end

endings.ACT_SKIN = function(work)
  local text = pick({
    locale.gettext("You skin the %s."),
    locale.gettext("You carefully remove the hide from the %s"),
    locale.gettext("The %s is challenging to skin, but you get a good hide from it."),
    locale.gettext("With a few deft slices you take the skin from the %s"),
  })
  work.user:add_msg({ type = MsgType.good, player = string.format(text, work.kind:nname(1)) })
  work.corpse:set_flag(flag_skinned)
  return true
end

---Cuts a corpse in four. The one that is there becomes the first quarter.
---@param user Character
---@param corpse Item
local quarter = function(user, corpse)
  corpse:set_flag(flag_quartered)
  user:add_msg({
    type = MsgType.good,
    player = string.format(
      locale.gettext("You roughly slice the corpse of %s into four parts and set them aside."),
      corpse:get_mtype():obj():nname(1)
    ),
  })
  for _ = 1, 3 do
    gapi.get_map():add_item(user:get_pos_ms(), corpse:copy())
  end
end

---@param params LuaActivityCallbackParams
---@param corpse Item
---@return Butchery
local begin_work = function(params, corpse)
  local user = params.user
  local method = params.activity:id_str()
  -- A tool can break or get lost during the work.
  local tool = user:best_quality(quality_for(method)) or -50
  local skill = user:get_skill_level(skill_survival)
  if method == "ACT_DISSECT" then
    skill = user:get_skill_level(skill_firstaid) // 2 + user:get_skill_level(skill_electronics) // 2 + tool
  end
  ---@type Butchery
  return {
    params = params,
    user = user,
    method = method,
    corpse = corpse,
    kind = corpse:get_mtype():obj(),
    size = math.tointeger(corpse:get_mtype():obj().size) or 0,
    skill = skill,
    tool = tool,
  }
end

---@param params LuaActivityCallbackParams
local TURN = function(params)
  if params.activity:lost_last_target() then
    params.user:add_msg({ type = MsgType.bad, player = locale.gettext("The corpse completely rotted away!") })
    params.activity:set_to_null()
    return
  end
  params.user:mod_stamina(-20)
end

---@param params LuaActivityCallbackParams
---@return boolean @whether there may be another corpse to work on
local FINISH = function(params)
  local user = params.user
  local activity = params.activity
  if activity:target_count() == 0 then
    activity:set_to_null()
    user:resume_multi_activity()
    return false
  end
  local corpse = activity:last_target()
  -- Corpses can disappear, or rise again.
  if not corpse or not corpse:is_corpse() then
    user:add_msg({ type = MsgType.info, player = locale.gettext("There's no corpse to butcher!") })
    return false
  end
  if activity.index ~= 0 then return start_corpse(params, corpse) end

  activity.index = 1
  if activity:id_str() == "ACT_QUARTER" then
    quarter(user, corpse)
    return true
  end

  local work = begin_work(params, corpse)
  if work.method == "ACT_DISMEMBER" then splatter({ work = work, type = work.kind:get_gib_type(), trails = false }) end
  if work.method ~= "ACT_DISSECT" and roll_butchery(work) <= -15 and one_in(2) then
    user:add_msg({
      type = MsgType.warning,
      player = pick({
        locale.gettext(
          "You hack up the corpse so unskillfully, that there is nothing left to salvage from this bloody mess."
        ),
        locale.gettext(
          "You wanted to cut the corpse, but instead you hacked the meat, spilled the guts all over it, and made a bloody mess."
        ),
        locale.gettext(
          "You made so many mistakes during the process that you doubt even vultures will be interested in what's left of it."
        ),
      }),
    })
    corpse:detach()
    activity:drop_last_target()
    make_mess(work)
    return true
  end

  -- Pouring a liquid can cancel the activity, which then has no targets.
  harvest(work)
  if work.method == "ACT_DISSECT" then extract_implants(work) end
  local keeps_corpse = endings[work.method](work)
  if not keeps_corpse then corpse:detach() end
  activity:drop_last_target()
  user:resume_multi_activity()
  return true
end

---@class ButcheryChoice
---@field method string
---@field hotkey string
---@field name string
---@field desc string
---@field needs? string @harvest type without which there is nothing to do
---@field lacks? string @what to say then
---@field dark? boolean @whether it needs no light

---@return ButcheryChoice[]
local list_choices = function()
  return {
    {
      method = "ACT_BUTCHER",
      hotkey = "B",
      name = locale.gettext("Quick butchery"),
      desc = locale.gettext(
        "This technique is used when you are in a hurry, but still want to harvest something from the corpse.  Yields are lower as you don't try to be precise, but it's useful if you don't want to set up a workshop.  Prevents zombies from raising."
      ),
    },
    {
      method = "ACT_BUTCHER_FULL",
      hotkey = "b",
      name = locale.gettext("Full butchery"),
      desc = locale.gettext(
        "This technique is used to properly butcher a corpse.  For corpses larger than medium size, you will require a rope & a tree, a butchering rack or a flat surface (for ex. a table, a leather tarp, etc.).  Yields are plentiful and varied, but it is time consuming."
      ),
    },
    {
      method = "ACT_BLEED",
      hotkey = "l",
      name = locale.gettext("Bleed corpse"),
      desc = locale.gettext(
        "Bleeding involves severing the carotid arteries and jugular veins, or the blood vessels from which they arise.  You need skill and an appropriately sharp and precise knife to do a good job."
      ),
      needs = "blood",
      lacks = locale.gettext("has no blood"),
    },
    {
      method = "ACT_FIELD_DRESS",
      hotkey = "f",
      name = locale.gettext("Field dress corpse"),
      desc = locale.gettext(
        "Technique that involves removing internal organs and viscera to protect the corpse from rotting from inside.  Yields internal organs.  Carcass will be lighter and will stay fresh longer.  Can be combined with other methods for better effects."
      ),
      needs = "offal",
      lacks = locale.gettext("has no organs"),
    },
    {
      method = "ACT_SKIN",
      hotkey = "s",
      name = locale.gettext("Skin corpse"),
      desc = locale.gettext(
        "Skinning a corpse is an involved and careful process that usually takes some time.  You need skill and an appropriately sharp and precise knife to do a good job.  Some corpses are too small to yield a full-sized hide and will instead produce scraps that can be used in other ways."
      ),
      needs = "skin",
      lacks = locale.gettext("has no skin"),
    },
    {
      method = "ACT_QUARTER",
      hotkey = "k",
      name = locale.gettext("Quarter corpse"),
      desc = locale.gettext(
        "By quartering a previously field dressed corpse you will acquire four parts with reduced weight and volume.  It may help in transporting large game.  This action destroys skin, hide, pelt, etc., so don't use it if you want to harvest them later."
      ),
    },
    {
      method = "ACT_DISMEMBER",
      hotkey = "m",
      name = locale.gettext("Dismember corpse"),
      desc = locale.gettext(
        "If you're aiming to just destroy a body outright and don't care about harvesting it, dismembering it will hack it apart in a very short amount of time but yields little to no usable flesh."
      ),
      dark = true,
    },
    {
      method = "ACT_DISSECT",
      hotkey = "d",
      name = locale.gettext("Dissect corpse"),
      desc = locale.gettext(
        "By careful dissection of the corpse, you will examine it for possible bionic implants, or discrete organs and harvest them if possible.  Requires scalpel-grade cutting tools, and ruins the corpse.  Your medical knowledge is most useful here."
      ),
    },
  }
end

---@param text string
---@return string
local red = function(text) return "<color_red>" .. text .. "</color>" end

---What the best tool of the avatar is like for a method.
---@param user Character
---@param method string
---@return string
local describe_tool = function(user, method)
  local level = user:best_quality(quality_for(method))
  if method == "ACT_DISSECT" then
    return level and string.format(locale.gettext("Your best tool has <color_cyan>%d fine cutting</color>."), level)
      or locale.gettext("You have no fine cutting tool.")
  end
  return level and string.format(locale.gettext("Your best tool has <color_cyan>%d butchering</color>."), level)
    or locale.gettext("You have no butchering tool.")
end

---Lets the avatar choose how to butcher these corpses, and starts the work.
---@param params ItemMenuParams
local MENU = function(params)
  local user = params.user
  local corpses = params.items
  local first = assert(corpses[1])
  local can_see = user:can_see_fine_details()
  local choices = list_choices()
  local menu = UiList.new()
  menu:desc_enabled(true)
  menu:text(locale.gettext("Choose type of butchery:"))
  for index, choice in ipairs(choices) do
    local moves = 0
    local has_part = not choice.needs
    for _, corpse in ipairs(corpses) do
      moves = moves + moves_to_cut(corpse, choice.method)
      if choice.needs then has_part = has_part or gives(corpse:get_mtype():obj(), choice.needs) end
    end
    local lit = can_see or choice.dark or false
    local note = TimeDuration.from_turns(moves // 100):to_clipped_string()
    if not lit then
      note = red(locale.gettext("can't see!"))
    elseif not has_part then
      note = red(choice.lacks or "")
    end
    local desc = choice.desc .. "  " .. describe_tool(user, choice.method)
    for _, problem in ipairs(consider({ user = user, corpse = first, method = choice.method }).problems) do
      desc = desc .. "\n" .. red(problem)
    end
    menu:add_w_col(index, choice.name, desc, note)
    local entry = assert(menu.entries[index])
    entry.enable = lit and has_part
    entry:set_hotkey(choice.hotkey)
  end
  local choice = choices[menu:query()]
  if not choice then return end
  user:assign_activity(ActivityTypeId.new(choice.method), 0, 1, 0, "")
  user:get_activity():add_targets(corpses)
end

return {
  activities = { BUTCHERY_TURN = TURN, BUTCHERY_FINISH = FINISH },
  menu = MENU,
}
