#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catalua/catalua_coord.h"
#include "catalua/catalua_impl.h"
#include "catalua/lua_options.h"
#include "catalua_bindings_game_internal.h"
#include "catalua_bindings_utils.h"
#include "catalua_luna_doc.h"
#include "character.h"
#include "color.h"
#include "crafting.h"
#include "game.h"
#include "game/iuse_software.h"
#include "item.h"
#include "item/iteminfo_query.h"
#include "itype.h"
#include "iuse.h"
#include "json.h"
#include "map/field.h"
#include "map/field_type.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "math/line.h"
#include "monster.h"
#include "mtype.h"
#include "npc.h"
#include "output.h"
#include "overmap/omdata.h"
#include "overmap/overmap.h"
#include "overmap/overmapbuffer.h"
#include "player.h"
#include "player_activity.h"
#include "ret_val.h"
#include "sounds.h"
#include "translations.h"
#include "trap.h"
#include "ui.h"
#include "units/units_utility.h"
#include "utils/string_formatter.h"
#include "utils/success_chance.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"
#include "vehicle/vpart_range.h"
#include "weather/weather.h"
#include "weather/weather_gen.h"
#include "weather/weather_type.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

/// Reads the next JSON value. An object becomes a table with text keys, and an array a list.
auto read_json_value(sol::state_view lua, JsonIn& jsin) -> sol::object {
    if (jsin.test_object()) {
        auto out = lua.create_table();
        jsin.start_object();
        while (!jsin.end_object()) {
            const auto key = jsin.get_member_name();
            out[key] = read_json_value(lua, jsin);
        }
        return out;
    }
    if (jsin.test_array()) {
        auto out = lua.create_table();
        jsin.start_array();
        while (!jsin.end_array()) { out.add(read_json_value(lua, jsin)); }
        return out;
    }
    if (jsin.test_string()) { return sol::make_object(lua, jsin.get_string()); }
    if (jsin.test_bool()) { return sol::make_object(lua, jsin.get_bool()); }
    if (jsin.test_null()) {
        jsin.skip_null();
        return sol::make_object(lua, sol::lua_nil);
    }
    const auto number = jsin.get_float();
    const auto whole = static_cast<int64_t>(number);
    return static_cast<double>(whole) == number
             ? sol::make_object(lua, whole)
             : sol::make_object(lua, number);
}

auto write_json_value(const sol::object& value, JsonOut& jsout) -> void {
    switch (value.get_type()) {
        case sol::type::string:
            return jsout.write(value.as<std::string>());
        case sol::type::boolean:
            return jsout.write(value.as<bool>());
        case sol::type::number:
            if (is_number_integer(sol::state_view(value.lua_state()), value)) {
                return jsout.write(value.as<int64_t>());
            }
            return jsout.write(value.as<double>());
        case sol::type::table:
            break;
        default:
            throw std::invalid_argument("JSON holds only tables, texts, numbers and booleans");
    }
    const auto table = value.as<sol::table>();
    if (table.empty() || table.size() > 0) {
        jsout.start_array();
        for (auto index = std::size_t{1}; index <= table.size(); ++index) {
            write_json_value(table.get<sol::object>(index), jsout);
        }
        jsout.end_array();
        return;
    }
    // In the order of their names, so that the same table always gives the same text.
    auto members = std::map<std::string, sol::object>{};
    table.for_each([&members](const sol::object& key, const sol::object& member) {
        members.emplace(key.as<std::string>(), member);
    });
    jsout.start_object();
    for (const auto& [name, member] : members) {
        jsout.member(name);
        write_json_value(member, jsout);
    }
    jsout.end_object();
}

/// The topmost item on a tile that is larger than `min_volume`, or null.
auto top_item(const tripoint_bub_ms& pos, const units::volume& min_volume) -> item* {
    for (auto* const it : get_map().i_at(pos)) {
        if (it->volume() > min_volume) { return it; }
    }
    return nullptr;
}

/// Everything that can be seen on some tiles, from the options table of gapi.get_visible_tiles.
auto lua_visible_tiles(const sol::table& opts, sol::this_state state) -> sol::table {
    static constexpr auto known = std::to_array<std::string_view>(
        {"from", "center", "radius", "min_item_volume"});
    cata::reject_unknown_options("gapi.get_visible_tiles", opts, known);
    const auto from = opts.get<tripoint_bub_ms>("from");
    const auto center = opts.get<tripoint_bub_ms>("center");
    const auto radius = opts.get_or("radius", 0);
    const auto min_volume =
        opts.get<sol::optional<units::volume>>("min_item_volume").value_or(0_ml);

    auto lua = sol::state_view(state);
    auto out = lua.create_table();
    auto vehicles = std::vector<const vehicle*>{};
    const auto& here = get_map();
    const auto range = rl_dist(from, center) + radius + 1;
    for (const auto& pos : here.points_in_radius(center, radius)) {
        if (!here.sees(from, pos, range)) { continue; }
        auto tile = lua.create_table();
        tile["pos"] = pos;
        tile["outside"] = here.is_outside(pos);
        const auto ter = here.ter(pos);
        tile["terrain"] = ter;
        tile["terrain_name"] = colorize(ter->name(), ter->color());
        tile["graffiti"] = here.graffiti_at(pos);
        if (here.has_furn(pos)) {
            tile["furniture"] = here.furn(pos);
            tile["sign"] = here.get_signage(pos);
        }
        if (const auto& trap = here.tr_at(pos); !trap.is_null() && trap.get_visibility() <= 1) {
            tile["trap"] = colorize(trap.name(), trap.color);
        }
        const auto& fields = here.field_at(pos);
        if (const auto* const entry = fields.find_field(fields.displayed_field_type())) {
            tile["field"] = string_format(
                _(description_affixes.at(fields.displayed_description_affix())),
                colorize(entry->name(), entry->color()));
        }
        if (const auto part = here.veh_at(pos)) {
            const auto& veh = part->vehicle();
            const auto seen = std::ranges::find(vehicles, &veh);
            tile["vehicle"] = static_cast<int>(seen - vehicles.begin()) + 1;
            tile["vehicle_name"] = veh.disp_name();
            tile["vehicle_part"] = part.part_displayed()->part().name();
            if (seen == vehicles.end()) { vehicles.push_back(&veh); }
        }
        if (const auto* const it = top_item(pos, min_volume)) {
            tile["item"] = it;
            tile["item_name"] =
                (it->damage() != 0 ? it->durability_indicator() : "")
                + colorize(it->tname(1, false), it->color_in_inventory());
        }
        tile["monster"] = g->critter_at<monster>(pos, false);
        tile["character"] = g->critter_at<Character>(pos);
        out.add(tile);
    }
    return out;
}

/// Shows a text that can be longer than the screen, from the options table of gapi.show_text.
auto lua_show_text(const sol::table& opts) -> void {
    static constexpr auto known = std::to_array<std::string_view>({"title", "text"});
    cata::reject_unknown_options("gapi.show_text", opts, known);
    const auto text = opts.get<std::string>("text");
    const auto title = opts.get_or<std::string>("title", "");
    g->invalidate_main_ui_adaptor();
    scrollable_text(
        [&]() -> catacurses::window {
            const auto lines = foldstring(text, FULL_SCREEN_WIDTH - 2);
            auto width = utf8_width(title, true);
            for (const auto& line : lines) { width = std::max(width, utf8_width(line, true)); }
            width = std::min(TERMX, width + 2);
            const auto height = std::min(TERMY, static_cast<int>(lines.size()) + 2);
            return catacurses::
                newwin(height, width, point((TERMX - width) / 2, (TERMY - height) / 2));
        },
        title, text);
}

/// Lets the player choose one of some places, from the options table of gapi.choose_place.
auto lua_choose_place(const sol::table& opts) -> sol::optional<int> {
    static constexpr auto known = std::to_array<std::string_view>({"title", "places"});
    cata::reject_unknown_options("gapi.choose_place", opts, known);
    const auto places = opts.get<sol::table>("places");
    auto menu = uilist{};
    menu.text = opts.get<std::string>("title");
    auto points = std::vector<tripoint_bub_ms>{};
    for (auto index = std::size_t{1}; index <= places.size(); ++index) {
        const auto place = places.get<sol::table>(index);
        menu.addentry(
            static_cast<int>(index), true, MENU_AUTOASSIGN, place.get<std::string>("text"));
        points.push_back(place.get<tripoint_bub_ms>("pos"));
    }
    auto callback = pointmenu_cb(points);
    menu.callback = &callback;
    menu.query();
    return menu.ret > 0 ? sol::optional<int>(menu.ret) : sol::nullopt;
}

/// What an item says about itself, limited to the named parts.
auto lua_item_text(const item& it, const sol::table& parts) -> std::string {
    static const auto names = std::map<std::string, iteminfo_parts>{
        {"description", iteminfo_parts::DESCRIPTION},
        {"notes", iteminfo_parts::DESCRIPTION_NOTES},
        {"contents", iteminfo_parts::DESCRIPTION_CONTENTS},
    };
    auto wanted = std::vector<iteminfo_parts>{};
    for (auto index = std::size_t{1}; index <= parts.size(); ++index) {
        const auto name = parts.get<std::string>(index);
        const auto found = names.find(name);
        if (found == names.end()) {
            throw std::invalid_argument(
                string_format("gapi.get_item_text: unknown part \"%s\"", name));
        }
        wanted.push_back(found->second);
    }
    return it.info_string(iteminfo_query(wanted), 1);
}

/// What the weather instruments of a character would show where it stands.
auto lua_weather_readings(const Character& who, sol::this_state state) -> sol::table {
    const auto& here = get_map();
    const auto& weather = get_weather();
    const auto& air = weather.get_precise();
    const auto pos = who.bub_pos();
    const auto sheltered = g->is_sheltered(pos);
    const auto temperature = weather.get_temperature(who.abs_pos());

    auto out = sol::state_view(state).create_table();
    out["temperature"] = print_temperature(temperature);
    if (here.has_flag(TFLAG_SWIMMABLE, pos)) {
        const auto water =
            weather.get_cur_weather_gen()
                .water_temperatures({.tracks = {{.pos = who.abs_pos().xy()}}, .seed = g->get_seed()})
                .at(0);
        out["water_temperature"] = print_temperature(water);
    }
    out["humidity"] = print_humidity(
        get_local_humidity(air.humidity, weather.weather_id, sheltered));
    out["pressure"] = print_pressure(static_cast<int>(air.pressure));

    auto vehicle_wind = units::speed{};
    if (const auto part = here.veh_at(pos)) {
        vehicle_wind = units::from_meters_per_second(
            cmps_to_mps(std::abs(part->vehicle().velocity)));
    }
    const auto wind = get_local_windpower({
        .windpower = weather.windspeed + vehicle_wind,
        .omter = get_overmapbuffer(who.get_dimension()).ter(who.abs_omt_pos()),
        .location = who.abs_pos(),
        .winddirection = weather.winddirection,
        .sheltered = sheltered,
    });
    const auto chill = get_local_windchill({
        .temperature_f = static_cast<double>(units::to_fahrenheit(air.temperature)),
        .humidity = air.humidity,
        .wind = wind,
    });
    out["wind"] = convert_velocity(
        static_cast<int>(std::lround(100 * units::to_meters_per_second(wind))), VU_VEHICLE);
    out["wind_unit"] = std::string(velocity_units(VU_VEHICLE));
    out["wind_direction"] = get_dirstring(weather.winddirection);
    out["feels_like"] = print_temperature(chill + units::to_fahrenheit(temperature));
    return out;
}

/// The radio towers that the avatar can receive.
auto lua_radio_stations(sol::this_state state) -> sol::table {
    auto lua = sol::state_view(state);
    auto out = lua.create_table();
    for (const auto& station : get_active_overmapbuffer().find_all_radio_stations()) {
        out.add(lua.create_table_with(
            "frequency", station.tower->frequency, "strength", station.signal_strength, "pos",
            tripoint_abs_sm(station.abs_sm_pos, get_avatar().abs_sm_pos().z()), "direction",
            direction_from(get_avatar().abs_sm_pos().xy(), station.abs_sm_pos), "message",
            station.tower->message, "is_weather_radio",
            station.tower->type == radio_type::WEATHER_RADIO, "is_broadcast",
            station.tower->type == radio_type::MESSAGE_BROADCAST));
    }
    return out;
}

/// The use actions of an item, with whether this character can start each of them now.
auto lua_item_uses(const Character& who, const item& it, sol::this_state state) -> sol::table {
    auto lua = sol::state_view(state);
    auto out = lua.create_table();
    for (const auto& [id, action] : it.type->use_methods) {
        const auto usable = action.can_call(who, it, false, who.bub_pos());
        out.add(lua.create_table_with(
            "id", id, "name", action.get_name(), "usable", usable.success(), "reason",
            usable.str()));
    }
    return out;
}

/// How long the charge of a running tool lasts, or nothing if it uses none over time.
auto lua_time_left(const item& it) -> sol::optional<time_duration> {
    const auto* const magazine = it.magazine_current();
    if (magazine == nullptr || !it.type->tool || it.type->tool->turns_per_charge <= 0) {
        return sol::nullopt;
    }
    return time_duration::from_turns(
        magazine->ammo_remaining() * it.type->tool->turns_per_charge - it.turns_active);
}

auto read_hacker(const std::string& function, const Character& who, const sol::table& opts)
    -> success_chance::hacker {
    static constexpr auto known = std::to_array<std::string_view>({"robot", "best"});
    cata::reject_unknown_options(function, opts, known);
    return {.computer = who.get_skill_level(skill_id("computer")),
            .intelligence = who.int_cur,
            .best = opts.get_or("best", false)};
}

} // namespace

auto cata::detail::reg_game_api_devices(luna::userlib& lib) -> void {
    DOC("Everything that can be seen from `from` on the tiles up to `radius` tiles around `center`.");
    DOC("@class VisibleTile");
    DOC("@field pos TripointBubMs");
    DOC("@field outside boolean");
    DOC("@field terrain TerIntId");
    DOC("@field terrain_name string Name with its color.");
    DOC("@field graffiti string Empty if there is none.");
    DOC("@field furniture? FurnIntId");
    DOC("@field sign? string What is written on the furniture, or empty.");
    DOC("@field trap? string Name with its color, of a trap that anyone notices.");
    DOC("@field field? string A part of a sentence about the field that shows, such as ` covered in blood`.");
    DOC("@field vehicle? integer The same number on each tile of one vehicle.");
    DOC("@field vehicle_name? string");
    DOC("@field vehicle_part? string The part that shows.");
    DOC("@field item? Item The topmost item larger than `min_item_volume`.");
    DOC("@field item_name? string Name of the item with its damage and color.");
    DOC("@field monster? Monster Leaves out hallucinations.");
    DOC("@field character? Character");
    DOC("@class VisibleTilesOptions");
    DOC("@field from TripointBubMs");
    DOC("@field center TripointBubMs");
    DOC("@field radius? integer Defaults to 0.");
    DOC("@field min_item_volume? Volume Defaults to 0 ml.");
    DOC_PARAMS("opts: VisibleTilesOptions");
    DOC_RETURNS("VisibleTile[]");
    luna::set_fx(lib, "get_visible_tiles", &lua_visible_tiles);
    DOC("Whether nothing between two tiles blocks the view. Light does not matter.");
    luna::set_fx(
        lib, "has_clear_view", [](const tripoint_bub_ms& from, const tripoint_bub_ms& to) -> bool {
            return get_map().sees(from, to, rl_dist(from, to) + 3);
        });
    DOC("What is around a tile: `overmap_terrain` and `weather`, both names with their colors.");
    DOC_RETURNS("{ overmap_terrain: string, weather: string }");
    luna::set_fx(
        lib, "get_surroundings", [](const tripoint_bub_ms& pos, sol::this_state lua) -> sol::table {
            const auto place = get_active_overmapbuffer().ter(
                project_to<coords::omt>(bub_to_abs(pos)));
            const auto& weather = *get_weather().weather_id;
            return sol::state_view(lua).create_table_with(
                "overmap_terrain", colorize(place->get_name(), place->get_color()), "weather",
                colorize(weather.name.translated(), weather.color));
        });
    DOC("How a character looks to others: `looks`, a list of descriptions, and `mutations`, a text that is empty without visible ones.");
    DOC_RETURNS("{ looks: string[], mutations: string }");
    luna::set_fx(lib, "get_appearance", [](const Character& who, sol::this_state lua) -> sol::table {
        return sol::state_view(lua).create_table_with(
            "looks", sol::as_table(who.get_apperance_description()), "mutations",
            who.visible_mutations(0));
    });
    DOC("What an item says about itself. `parts` is a list of `description`, `notes` and `contents`.");
    DOC_PARAMS("item: Item", "parts: string[]");
    luna::set_fx(lib, "get_item_text", &lua_item_text);
    DOC("The use actions of an item, for the character that would use it.");
    DOC("@class ItemUse");
    DOC("@field id string Name of the action, for `gapi.invoke_item`.");
    DOC("@field name string");
    DOC("@field usable boolean");
    DOC("@field reason string Why it is not usable, or empty.");
    DOC_RETURNS("ItemUse[]");
    luna::set_fx(lib, "get_item_uses", &lua_item_uses);
    DOC("Lets a character run a use action of an item, with what it costs.");
    DOC_PARAMS("who: Character", "opts: { item: Item, action: string }");
    luna::set_fx(lib, "invoke_item", [](Character& who, const sol::table& opts) -> void {
        static constexpr auto known = std::to_array<std::string_view>({"item", "action"});
        cata::reject_unknown_options("gapi.invoke_item", opts, known);
        who.as_player()->invoke_item(&opts.get<item&>("item"), opts.get<std::string>("action"));
    });
    DOC("Lets the avatar read a book. Returns whether it started.");
    luna::set_fx(lib, "read", [](item& book) -> bool { return get_avatar().read(&book); });
    DOC("Lets the avatar take an item apart. Asks first and says what is missing.");
    luna::set_fx(lib, "disassemble", [](item& it) -> void {
        crafting::disassemble(get_avatar(), it);
    });
    DOC("How long the charge of a running tool lasts. Nil if time does not use it up.");
    DOC_RETURNS("TimeDuration?");
    luna::set_fx(lib, "get_time_left", &lua_time_left);
    DOC("Whether a character has this exact item, also inside another one.");
    luna::set_fx(lib, "is_carrying", [](const Character& who, const item& it) -> bool {
        return who.has_item(it);
    });
    DOC("How strongly the items that a character carries leak, by flag, such as `RADIOACTIVE`.");
    luna::set_fx(lib, "get_leak_level", [](const Character& who, const flag_id& flag) -> int {
        return who.leak_level(flag);
    });
    DOC("The character learns that a type of monster exists.");
    luna::set_fx(lib, "learn_creature_type", [](Character& who, const mtype_id& type) -> void {
        who.set_knows_creature_type(type);
    });
    DOC("Names the monsters that the activity of a character works on. Read them with `PlayerActivity.monsters`.");
    DOC_PARAMS("who: Character", "monsters: Monster[]");
    luna::
        set_fx(lib, "set_activity_monsters", [](Character& who, const sol::table& targets) -> void {
            auto& monsters = who.activity->monsters;
            monsters.clear();
            for (auto index = std::size_t{1}; index <= targets.size(); ++index) {
                monsters.emplace_back(g->shared_from(targets.get<const monster&>(index)));
            }
        });

    DOC("Shows a text that can be longer than the screen. Options: `text`, and optionally `title`.");
    DOC_PARAMS("opts: { text: string, title: string? }");
    luna::set_fx(lib, "show_text", &lua_show_text);
    DOC("Lets the player choose one of some places. The view moves to the selected one. Returns its number in the list, or nil.");
    DOC_PARAMS("opts: { title: string, places: { text: string, pos: TripointBubMs }[] }");
    DOC_RETURNS("integer?");
    luna::set_fx(lib, "choose_place", &lua_choose_place);
    DOC("Splits a text into lines of at most `width` columns, at spaces if possible.");
    DOC_RETURNS("string[]");
    luna::set_fx(lib, "fold_text", [](const std::string& text, const int width) {
        return sol::as_table(foldstring(text, width));
    });
    DOC_PARAMS("text: string", "choose: fun(): string");
    DOC("Garbles a text. `choose` is called for each character. It returns `keep`, `random` for a random one, or the one to show instead.");
    luna::set_fx(
        lib, "obscure_text",
        [](const std::string& text, const sol::protected_function& choose) -> std::string {
            return obscure_message(text, [&choose]() -> char {
                auto result = sol::protected_function_result(choose());
                check_func_result(result);
                const auto choice = result.get<std::string>();
                if (choice == "keep") { return -1; }
                return choice == "random" || choice.empty() ? 0 : choice.front();
            });
        });
    DOC("Lets the player play one of the games of handheld consoles. Returns its `score` and a `message` to show, which can be empty.");
    DOC_RETURNS("{ score: integer, message: string }");
    luna::set_fx(
        lib, "play_videogame", [](const std::string& name, sol::this_state lua) -> sol::table {
            auto message = std::string{};
            auto score = 0;
            play_videogame(name, message, score);
            return sol::state_view(lua).create_table_with("score", score, "message", message);
        });

    DOC("The radio towers that the avatar can receive.");
    DOC("@class RadioStation");
    DOC("@field frequency integer");
    DOC("@field strength integer How well it is received. More is better.");
    DOC("@field pos TripointAbsSm");
    DOC("@field direction Direction Where it is from the avatar.");
    DOC("@field message string");
    DOC("@field is_broadcast boolean Whether it sends `message`.");
    DOC("@field is_weather_radio boolean Whether it sends the forecast for its place.");
    DOC_RETURNS("RadioStation[]");
    luna::set_fx(lib, "get_radio_stations", &lua_radio_stations);
    DOC("Radiation of a tile in mSv per hour.");
    luna::set_fx(lib, "get_radiation", [](const tripoint_bub_ms& pos) -> int {
        return get_map().get_radiation(pos);
    });
    DOC("The weather forecast for the area around a place.");
    luna::set_fx(lib, "get_weather_forecast", [](const tripoint_abs_sm& pos) -> std::string {
        return weather_forecast(pos.xy());
    });
    DOC("What weather instruments show where a character stands, in the units that the player chose.");
    DOC("@class WeatherReadings");
    DOC("@field temperature string");
    DOC("@field water_temperature? string Only in water.");
    DOC("@field humidity string");
    DOC("@field pressure string");
    DOC("@field wind number");
    DOC("@field wind_unit string");
    DOC("@field wind_direction string");
    DOC("@field feels_like string");
    DOC_RETURNS("WeatherReadings");
    luna::set_fx(lib, "get_weather_readings", &lua_weather_readings);
    DOC("Lets a character hear music for a turn, which improves its mood. At `\"0 dB\"` it comes from earphones, which nobody else hears.");
    DOC("Options: `pos`, where it comes from, `volume`, such as `\"40 dB\"`, and `max_morale`.");
    DOC_PARAMS("who: Character",
               "opts: { pos: TripointBubMs, volume: string|integer, max_morale: integer }");
    luna::set_fx(lib, "play_music", [](Character& who, const sol::table& opts) -> void {
        static constexpr auto known = std::to_array<std::string_view>(
            {"pos", "volume", "max_morale"});
        cata::reject_unknown_options("gapi.play_music", opts, known);
        iuse::play_music(
            *who.as_player(), opts.get<tripoint_bub_ms>("pos"),
            cata::decibels_from_lua(opts.get<sol::object>("volume")), opts.get<int>("max_morale"));
    });
    DOC("Whether an audio channel plays something.");
    luna::set_fx(lib, "is_sound_channel_playing", &sfx::is_channel_playing);
    DOC("Fades out what an audio channel plays.");
    luna::set_fx(lib, "stop_sound_channel", [](const sfx::channel channel) -> void {
        sfx::fade_audio_channel(channel, 300);
    });

    DOC("Rolls whether a character takes over a robot. At 0 or more it works. From -2, the robot short circuits instead.  ");
    DOC("`best` gives the best roll that the character can get, to warn about a hopeless try.");
    DOC_PARAMS("who: Character", "opts: { robot: Monster, best: boolean? }");
    luna::set_fx(
        lib, "roll_robot_override", [](const Character& who, const sol::table& opts) -> double {
            const auto& robot = opts.get<const monster&>("robot");
            return success_chance::robot_override(
                read_hacker("gapi.roll_robot_override", who, opts),
                {.difficulty = robot.type->difficulty, .mech = robot.has_flag(MF_RIDEABLE_MECH)});
        });
    DOC("Rolls whether a character decrypts storage media. Above 0 it works. From -10 down, the media can lose its data.  ");
    DOC("`best` gives the best roll that the character can get, to warn about a hopeless try.");
    DOC_PARAMS("who: Character", "opts: { best: boolean? }");
    luna::set_fx(lib, "roll_decryption", [](const Character& who, const sol::table& opts) -> int {
        return success_chance::decrypt_memory_card(read_hacker("gapi.roll_decryption", who, opts));
    });

    DOC("Reads a JSON text: an object becomes a table and an array a list. Nil if the text is not valid JSON.");
    DOC_RETURNS("any");
    luna::set_fx(lib, "parse_json", [](const std::string& text, sol::this_state lua) -> sol::object {
        try {
            auto stream = std::istringstream(text);
            auto jsin = JsonIn(stream);
            return read_json_value(sol::state_view(lua), jsin);
        } catch (const JsonError&) { return sol::make_object(lua, sol::lua_nil); }
    });
    DOC("Writes a value as JSON text. A list and an empty table become an array, any other table an object.");
    luna::set_fx(lib, "to_json", [](const sol::object& value) -> std::string {
        auto stream = std::ostringstream{};
        auto jsout = JsonOut(stream);
        write_json_value(value, jsout);
        return stream.str();
    });
}
