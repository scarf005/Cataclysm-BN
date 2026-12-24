-- Describes in words what a photo shows.

local fill = require("lua/examine_common").fill

local effect_glowy_led = EffectTypeId.new("glowy_led")
local effect_ridden = EffectTypeId.new("ridden")
local effect_riding = EffectTypeId.new("riding")
local effect_sad = EffectTypeId.new("sad")
local species_hallucination = SpeciesTypeId.new("HALLUCINATION")

---Smaller items in the background do not show.
local min_background_volume = Volume.from_milliliter(490)
local photo_radius = 2

---Terrain with one of these flags or ids is worth a mention.
local notable_flags = {
  "HIDE_PLACE",
  "FUNGUS",
  "TREE",
  "PERMEABLE",
  "SHRUB",
  "PLACE_ITEM",
  "GROWTH_HARVEST",
  "GROWTH_MATURE",
  "GOES_UP",
  "GOES_DOWN",
  "RAMP",
  "SHARP",
  "SIGN",
  "CLIMBABLE",
}
local notable_terrain = {
  t_pit_covered = true,
  t_grave_new = true,
  t_grave = true,
  t_pit = true,
  t_pit_shallow = true,
  t_pit_corpsed = true,
  t_pit_spiked = true,
  t_pit_spiked_covered = true,
  t_pit_glass = true,
  t_utility_light = true,
}
---Terrain with another examine action than these is worth a mention too.
local plain_actions = { "none", "fungus", "water_source", "dirtmound" }

local scene = {}

---@param text string
---@param color string
---@return string
local colored = function(text, color) return string.format("<color_%s>%s</color>", color, text) end

---@param name string
---@return string
scene.highlight = function(name) return colored(name, "light_blue") end
local highlight = scene.highlight

---Joins texts to a list as in a sentence.
---@param texts string[]
---@return string
scene.list = function(texts)
  if #texts < 2 then return texts[1] or "" end
  local last = #texts > 2 and locale.gettext(", and ") or locale.gettext(" and ")
  return table.concat(texts, locale.gettext(", "), 1, #texts - 1) .. last .. texts[#texts]
end
local list = scene.list

---Names of things with how often each was seen, in the order of the first sight.
---@class PhotoThings
---@field names string[]
---@field counts table<string, integer>

---@return PhotoThings
local new_things = function() return { names = {}, counts = {} } end

---@param things PhotoThings
---@param name string
local add_thing = function(things, name)
  if not things.counts[name] then
    table.insert(things.names, name)
    things.counts[name] = 0
  end
  things.counts[name] = things.counts[name] + 1
end

---@param things PhotoThings
---@param name string
local drop_thing = function(things, name)
  local count = things.counts[name]
  if count and count > 0 then things.counts[name] = count - 1 end
end

---Texts of the things for a list, and how many things there are.
---@param things PhotoThings
---@param article string
---@return string[], integer
local describe_things = function(things, article)
  local texts, total = {}, 0
  for _, name in ipairs(things.names) do
    local count = things.counts[name] or 0
    if count == 1 then
      table.insert(texts, article .. name)
    elseif count > 1 then
      table.insert(texts, string.format("%d %s", count, name))
    end
    total = total + count
  end
  return texts, total
end

---@return string
local article_a = function()
  return locale.pgettext("Article 'a', replace it with empty string if it is not used in language", "a ")
end

---Adds the trap and the field of a tile to the name of something on it.
---@param tile VisibleTile
---@param name string
---@return string
local with_surface = function(tile, name)
  local trap = tile.trap and tile.trap .. locale.gettext(" on ") or ""
  return trap .. name .. (tile.field or "")
end

---@param tile VisibleTile
---@return string
local terrain_text = function(tile)
  if tile.graffiti == "" then return tile.terrain_name end
  return tile.terrain_name .. string.format(locale.gettext(' with graffiti "%s"'), tile.graffiti)
end

---@param tile VisibleTile
---@return boolean
local is_notable = function(tile)
  local terrain = tile.terrain:obj()
  if tile.graffiti ~= "" or not terrain.open:is_null() then return true end
  if notable_terrain[tile.terrain:str_id():str()] then return true end
  for _, flag in ipairs(notable_flags) do
    if terrain:has_flag(flag) then return true end
  end
  for _, action in ipairs(plain_actions) do
    if terrain:has_examine_action(action) then return false end
  end
  return true
end

---The furniture on a tile with what is on it, or nil.
---@param tile VisibleTile
---@return string?
local furniture_text = function(tile)
  if not tile.furniture then return nil end
  local furniture = tile.furniture:obj()
  local text = colored(furniture:name(), "yellow")
  if tile.sign and tile.sign ~= "" then
    text = text .. string.format(locale.gettext(' with message "%s"'), tile.sign)
  end
  if tile.item_name and not furniture:has_flag("CONTAINER") and not furniture:has_flag("SEALED") then
    text = text .. string.format(locale.gettext(" with %s on it"), tile.item_name)
  end
  return text
end

---@class PhotoScene
---@field tiles VisibleTile[]
---@field described table<VisibleTile, boolean> Tiles that the text already covers.
---@field vehicles table<integer, boolean> Vehicles that the text already covers.

---@class PhotoSurroundings
---@field furniture PhotoThings
---@field vehicles PhotoThings
---@field items PhotoThings
---@field terrain PhotoThings
---@field stands_on string What is on the tile of the figure.

---Collects what is on some tiles. `figure` is the tile of the person or monster that they surround.
---@param photo PhotoScene
---@param opts { tiles: VisibleTile[], center: TripointBubMs, figure: boolean }
---@return PhotoSurroundings
local collect = function(photo, opts)
  ---@type PhotoSurroundings
  local around = {
    furniture = new_things(),
    vehicles = new_things(),
    items = new_things(),
    terrain = new_things(),
    stands_on = "",
  }
  for _, tile in ipairs(opts.tiles) do
    local is_center = tile.pos == opts.center
    local is_figure = is_center and opts.figure
    if is_figure or not photo.described[tile] then
      photo.described[tile] = true
      local furniture = furniture_text(tile)
      local kind, text = nil, nil
      if furniture then
        kind, text = around.furniture, with_surface(tile, furniture)
      elseif tile.vehicle then
        local name = highlight(tile.vehicle_name or "")
        local is_known = photo.vehicles[tile.vehicle]
        photo.vehicles[tile.vehicle] = true
        if is_center then
          --~ %1$s: vehicle part name, %2$s: vehicle name
          around.stands_on = fill(locale.pgettext("vehicle part", "%1$s from %2$s"), tile.vehicle_part or "", name)
          if is_known then drop_thing(around.vehicles, name) end
        elseif not is_known then
          add_thing(around.vehicles, name)
        end
      elseif tile.item_name then
        kind, text = around.items, with_surface(tile, tile.item_name)
        if is_figure then
          --~ %1$s: terrain description, %2$s: item name
          text = fill(locale.pgettext("terrain and item", "%1$s with a %2$s"), terrain_text(tile), text)
        end
      elseif is_notable(tile) then
        kind, text = around.furniture, with_surface(tile, terrain_text(tile))
      elseif is_figure or tile.field or tile.trap then
        kind, text = around.terrain, with_surface(tile, terrain_text(tile))
      end
      if kind and text then
        if is_figure then
          around.stands_on = text
        else
          add_thing(kind, text)
        end
      end
    end
  end
  return around
end

---@class FigureState
---@field effect string
---@field text string?
---@field pose string?
---@field above integer? The effect shows from the next intensity on. Defaults to 0.

---What effects of a person or monster a photo shows.
---@return FigureState[]
local figure_states = function()
  local text = locale.gettext
  return {
    { effect = "onfire", text = text(" is on <color_red>fire</color>. ") },
    { effect = "bleed", text = text(" is <color_red>bleeding</color>. "), above = 1 },
    { effect = "happy", text = text(" looks <color_green>happy</color>. "), above = 13 },
    { effect = "downed", pose = text("downed") },
    { effect = "in_pit", pose = text("stuck") },
    { effect = "stunned", text = text(" is <color_blue>stunned</color>. ") },
    { effect = "dazed", text = text(" is <color_blue>dazed</color>. ") },
    { effect = "beartrap", text = text(" is stuck in beartrap. ") },
    { effect = "laserlocked", text = text(" have tiny <color_red>red dot</color> on body. ") },
    { effect = "boomered", text = text(" is covered in <color_magenta>bile</color>. ") },
    { effect = "glowing", text = text(" is covered in <color_yellow>glowing goo</color>. ") },
    { effect = "slimed", text = text(" is covered in <color_green>thick goo</color>. ") },
    { effect = "corroding", text = text(" is covered in <color_light_green>acid</color>. ") },
    { effect = "sap", text = text(" is coated in <color_brown>sap</color>. ") },
    { effect = "webbed", text = text(" is covered in <color_dark_gray>webs</color>. ") },
    { effect = "spores", text = text(" is covered in <color_green>spores</color>. "), above = 1 },
    {
      effect = "crushed",
      text = text(" lies under <color_dark_gray>collapsed debris</color>. "),
      pose = text("lies"),
    },
    { effect = "lack_sleep", text = text(" looks <color_dark_gray>very tired</color>. ") },
    { effect = "lying_down", text = text(" is <color_dark_blue>sleeping</color>. "), pose = text("lies") },
    { effect = "sleep", text = text(" is <color_dark_blue>sleeping</color>. "), pose = text("lies") },
    { effect = "haslight", text = text(" is <color_yellow>lit</color>. ") },
    { effect = "saddled", text = text(" is <color_dark_gray>saddled</color>. ") },
    { effect = "harnessed", text = text(" is being <color_dark_gray>harnessed</color> by a vehicle. ") },
    { effect = "monster_armor", text = text(" is <color_dark_gray>wearing armor</color>. ") },
    { effect = "has_bag", text = text(" have <color_dark_gray>bag</color> attached. ") },
    { effect = "tied", text = text(" is <color_dark_gray>tied</color>. ") },
    { effect = "bouldering", pose = text("balancing") },
  }
end

---@param creature Creature
---@param subject string
---@return { text: string, pose: string? }
local describe_state = function(creature, subject)
  local texts = {}
  local pose = nil
  for _, state in ipairs(figure_states()) do
    if creature:get_effect_int(EffectTypeId.new(state.effect)) > (state.above or 0) then
      if state.text then table.insert(texts, subject .. state.text) end
      pose = state.pose or pose
    end
  end
  local sadness = creature:get_effect_int(effect_sad)
  if sadness > 950 then
    table.insert(texts, subject .. locale.pgettext("Someone", " looks <color_blue>depressed</color>. "))
  elseif sadness > 500 then
    table.insert(texts, subject .. locale.pgettext("Someone", " looks <color_blue>sad</color>. "))
  end
  if creature:get_pain() > 30 then
    table.insert(texts, subject .. locale.pgettext("Someone", " is writhing in <color_red>pain</color>. "))
  end
  if creature:has_effect(effect_riding) then
    pose = locale.gettext("rides")
    local mount = gapi.get_monster_at(creature:bub_pos(), false)
    if mount then
      table.insert(texts, subject .. string.format(locale.gettext(" is riding %s. "), highlight(mount:name(1))))
    end
  end
  if creature:has_effect(effect_glowy_led) then
    table.insert(texts, locale.gettext("A bionic LED is <color_yellow>glowing</color> softly. "))
  end
  return { text = (table.concat(texts):gsub(" $", "")), pose = pose }
end

---@param who Character
---@return string
local describe_looks = function(who)
  local appearance = gapi.get_appearance(who)
  local texts = {}
  if #appearance.looks > 0 then
    table.insert(texts, who.name .. locale.gettext(" has ") .. list(appearance.looks) .. ".")
  end
  local weapon = who:wielded_items()[1]
  if who:is_armed() and weapon then
    table.insert(texts, who.name .. locale.gettext(" is wielding a ") .. weapon:tname(1, true, 0) .. ".")
  end
  local worn = {}
  for _, item in ipairs(who:get_worn_items()) do
    table.insert(worn, item:tname(1, true, 0))
  end
  local clothes = #worn > 0 and locale.gettext("is wearing: ") .. list(worn) .. "."
    or locale.gettext("is not wearing anything.")
  table.insert(texts, who.name .. " " .. clothes)
  if appearance.mutations ~= "" then table.insert(texts, locale.gettext("Traits: ") .. appearance.mutations) end
  return table.concat(texts, "\n\n")
end

---@param monster Monster
---@return string
local quote_description = function(monster) return '"' .. monster:get_type():obj():get_description() .. '"' end

---@param monster Monster
---@return boolean
scene.is_unreal = function(monster)
  return monster:is_hallucination() or monster:get_type():obj():in_species(species_hallucination)
end

---The tiles next to another one.
---@param tiles VisibleTile[]
---@param center TripointBubMs
---@return VisibleTile[]
local neighbors = function(tiles, center)
  local near = {}
  for _, tile in ipairs(tiles) do
    if math.abs(tile.pos.x - center.x) <= 1 and math.abs(tile.pos.y - center.y) <= 1 then table.insert(near, tile) end
  end
  return near
end

---@class PhotoFigure
---@field name string
---@field text string

---@param photo PhotoScene
---@param opts { creature: Creature, name: string, subject: string, pose: string, tile: VisibleTile }
---@return PhotoFigure
local describe_figure = function(photo, opts)
  local center = opts.tile.pos
  local state = describe_state(opts.creature, opts.subject)
  local around = collect(photo, { tiles = neighbors(photo.tiles, center), center = center, figure = true })
  local text = (state.pose or opts.pose)
    .. string.format(locale.pgettext("someone stands/sits *on* something", " on %s."), around.stands_on)
  if state.text ~= "" then text = text .. " " .. state.text end
  local nearby, total = {}, 0
  for _, group in ipairs({
    { things = around.furniture, article = article_a() },
    -- The name of a vehicle already includes "the".
    { things = around.vehicles, article = "" },
    { things = around.items, article = article_a() },
    { things = around.terrain, article = article_a() },
  }) do
    local texts, count = describe_things(group.things, group.article)
    for _, thing in ipairs(texts) do
      table.insert(nearby, thing)
    end
    total = total + count
  end
  if #nearby > 0 then
    text = text .. " " .. string.format(locale.vgettext("Nearby is %s.", "Nearby are %s.", total), list(nearby))
  end
  return { name = opts.name, text = text }
end

---@class PhotoPeople
---@field figures PhotoFigure[]
---@field looks PhotoFigure[] What each of them looks like.
---@field monsters Monster[]
---@field characters Character[]

---@param photo PhotoScene
---@param aim TripointBubMs
---@return PhotoPeople
local describe_people = function(photo, aim)
  ---@type PhotoPeople
  local people = { figures = {}, looks = {}, monsters = {}, characters = {} }
  ---@param tile VisibleTile
  ---@param opts { creature: Creature, name: string, subject: string, pose: string, looks: string }
  local add = function(tile, opts)
    table.insert(people.looks, { name = opts.name, text = opts.looks })
    local figure = describe_figure(photo, {
      creature = opts.creature,
      name = opts.name,
      subject = opts.subject,
      pose = opts.pose,
      tile = tile,
    })
    table.insert(people.figures, tile.pos == aim and 1 or #people.figures + 1, figure)
  end
  for _, tile in ipairs(photo.tiles) do
    local monster, who = tile.monster, tile.character
    if monster and monster:has_effect(effect_ridden) then
      -- Only the avatar can ride.
      who = gapi.get_avatar()
      table.insert(people.looks, { name = monster:name(1), text = quote_description(monster) })
    end
    if who then
      if not who:is_hallucination() then
        local is_low = who:get_movement_mode() == CharacterMoveMode.crouch
        table.insert(people.characters, who)
        add(tile, {
          creature = who,
          name = who.name,
          subject = who.name,
          pose = is_low and locale.gettext("is sitting") or locale.gettext("is standing"),
          looks = describe_looks(who),
        })
      end
    elseif monster and not scene.is_unreal(monster) then
      table.insert(people.monsters, monster)
      add(tile, {
        creature = monster,
        name = monster:name(1),
        subject = locale.pgettext("Pronoun", "It"),
        pose = locale.gettext("is standing"),
        looks = quote_description(monster),
      })
    end
  end
  return people
end

---What the photo is of if nobody is on it. Takes that out of the background.
---@param tile VisibleTile
---@param background PhotoSurroundings
---@return { name: string, text: string }
local describe_center = function(tile, background)
  local furniture = furniture_text(tile)
  if tile.vehicle then
    local name = highlight(tile.vehicle_name or "")
    drop_thing(background.vehicles, name)
    return { name = name, text = name .. "." }
  end
  if furniture and tile.furniture then
    local name = with_surface(tile, furniture)
    drop_thing(background.furniture, name)
    local text = name .. "."
    local kind = tile.furniture:obj()
    local description = kind:get_description()
    if description ~= "" then text = text .. "\n\n" .. colored(kind:name(), "yellow") .. ":\n" .. description end
    if tile.item and not kind:has_flag("CONTAINER") and not kind:has_flag("SEALED") then
      local details = gapi.get_item_text(tile.item, { "description", "notes", "contents" })
      text = text .. "\n\n" .. tile.item_name .. ":\n" .. details
    end
    return { name = name, text = text }
  end
  if tile.item and tile.item_name then
    local name = with_surface(tile, tile.item_name)
    drop_thing(background.items, name)
    local details = gapi.get_item_text(tile.item, { "description", "notes", "contents" })
    local place = string.format(locale.gettext("It lies on the %s."), terrain_text(tile))
    return { name = name, text = name .. ". " .. place .. "\n\n" .. name .. ":\n" .. details }
  end
  local name = with_surface(tile, terrain_text(tile))
  drop_thing(background.terrain, name)
  drop_thing(background.furniture, name)
  local description = tile.terrain:obj():get_description()
  local text = name .. "."
  if description ~= "" then text = text .. "\n\n" .. name .. ":\n" .. description end
  return { name = name, text = text }
end

---@param background PhotoSurroundings
---@return string
local describe_background = function(background)
  local text = ""
  local items, item_count = describe_things(background.items, article_a())
  if #items > 0 then
    local format = locale.vgettext(
      "There is something lying on the ground: %s.",
      "There are some things lying on the ground: %s.",
      item_count
    )
    text = text .. "\n\n" .. string.format(format, list(items))
  end
  local furniture, furniture_count = describe_things(background.furniture, article_a())
  if #furniture > 0 then
    local format = locale.vgettext(
      "Something is visible in the background: %s.",
      "Some objects are visible in the background: %s.",
      furniture_count
    )
    text = text .. "\n\n" .. string.format(format, list(furniture))
  end
  local vehicles, vehicle_count = describe_things(background.vehicles, "")
  if #vehicles > 0 then
    local format = locale.vgettext(
      "There is %s parked in the background.",
      "There are %s parked in the background.",
      vehicle_count
    )
    text = text .. "\n\n" .. string.format(format, list(vehicles))
  end
  local terrain, terrain_count = describe_things(background.terrain, "")
  if #terrain > 0 then
    local format =
      locale.vgettext("There is %s in the background.", "There are %s in the background.", terrain_count)
    text = text .. "\n\n" .. string.format(format, list(terrain))
  end
  return text
end

---@param now TimePoint
---@return string
local time_of_day = function(now)
  local hour = now:hour_of_day()
  if now:is_dawn() then return locale.gettext("<color_yellow>sunrise</color>") end
  if now:is_dusk() then return locale.gettext("<color_magenta>sunset</color>") end
  if now:is_night() then
    return hour == 0 and locale.gettext("<color_dark_gray>midnight</color>")
      or locale.gettext("<color_gray>night</color>")
  end
  if hour < 12 then return locale.gettext("<color_cyan>morning</color>") end
  if hour > 12 then return locale.gettext("<color_light_red>afternoon</color>") end
  return locale.gettext("<color_light_blue>midday</color>")
end

---Where the photo was taken, and the weather if it shows the sky.
---@param tiles VisibleTile[]
---@param aim TripointBubMs
---@return string
local describe_place = function(tiles, aim)
  local surroundings = gapi.get_surroundings(aim)
  local outside = 0
  for _, tile in ipairs(tiles) do
    if tile.outside then outside = outside + 1 end
  end
  local text
  local is_interior = outside < #tiles / 2
  if outside == #tiles then
    text = locale.gettext("\n\nThis photo was taken <color_dark_gray>outside</color>.")
  elseif outside == 0 then
    text = locale.gettext("\n\nThis photo was taken <color_dark_gray>inside</color>.")
  elseif is_interior then
    text = locale.gettext(
      "\n\nThis photo was taken mostly <color_dark_gray>inside</color>, but <color_dark_gray>outside</color> can be seen."
    )
  else
    text = locale.gettext(
      "\n\nThis photo was taken mostly <color_dark_gray>outside</color>, but <color_dark_gray>inside</color> can be seen."
    )
  end
  text = text
    .. "\n"
    .. string.format(locale.gettext("In the background you can see a %s"), surroundings.overmap_terrain)
    .. (is_interior and locale.gettext(" interior") or "")
    .. "."
  if outside > 0 and gapi.get_avatar():bub_pos().z >= 0 then
    text = text
      .. "\n\n"
      .. string.format(locale.gettext("It is %s. "), time_of_day(gapi.current_turn()))
      .. string.format(locale.gettext("The weather is %s."), surroundings.weather)
  end
  return text
end

---@class PhotoDescription
---@field name string
---@field description string
---@field monsters Monster[] Real monsters on the photo.
---@field characters Character[]

---Describes the photo that a camera at `from` takes of the tiles around `aim`.
---@param opts { from: TripointBubMs, aim: TripointBubMs }
---@return PhotoDescription
scene.describe = function(opts)
  local aim = opts.aim
  -- In the center, even the smallest item shows.
  local center = assert(gapi.get_visible_tiles({ from = aim, center = aim })[1], "a tile can always see itself")
  local tiles = gapi.get_visible_tiles({
    from = opts.from,
    center = aim,
    radius = photo_radius,
    min_item_volume = min_background_volume,
  })
  for _, tile in ipairs(tiles) do
    if tile.pos == aim then
      tile.item, tile.item_name = center.item, center.item_name
    end
  end
  ---@type PhotoScene
  local photo = { tiles = tiles, described = {}, vehicles = {} }
  local people = describe_people(photo, aim)
  local background = collect(photo, { tiles = tiles, center = aim, figure = false })

  local name
  local text = locale.gettext("This is a photo of ")
  if #people.figures > 0 then
    local names, details = {}, ""
    for _, figure in ipairs(people.figures) do
      table.insert(names, highlight(figure.name))
      details = details .. "\n\n" .. highlight(figure.name) .. " " .. figure.text
    end
    name = list(names)
    text = text .. name .. "." .. details
  else
    local subject = describe_center(center, background)
    name = subject.name
    text = text .. subject.text
  end
  text = text .. describe_background(background) .. describe_place(tiles, aim)

  -- Two monsters of the same name look the same.
  local described = {}
  for _, figure in ipairs(people.looks) do
    if not described[figure.name] then
      described[figure.name] = true
      local title = string.format(locale.gettext("%s's appearance:"), highlight(figure.name))
      text = text .. "\n\n" .. title .. "\n" .. figure.text
    end
  end
  local date = locale.pgettext("Date", "The photo was taken on %s.")
  text = text .. "\n\n" .. string.format(date, highlight(tostring(gapi.current_turn())))
  return { name = name, description = text, monsters = people.monsters, characters = people.characters }
end

return scene
