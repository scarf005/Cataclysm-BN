#include "game/creation.h"

#include "avatar.h"
#include "cata_utility.h"
#include "catalua/catalua_icallback_actor.h"
#include "debug.h"
#include "engine_client/calculation.h"
#include "json.h"
#include "mutation.h"
#include "name.h"
#include "newcharacter.h"
#include "options.h"
#include "rng.h"
#include "scenario.h"
#include "translations.h"
#include "type_id.h"
#include "utils/json_values.h"
#include "utils/mapsharing.h"
#include "utils/string_formatter.h"
#include "worldfactory.h"

#include <algorithm>
#include <array>
#include <exception>
#include <expected>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace creation {
using nlohmann::json;

namespace {

constexpr auto kinds = std::array{
    "profession", "scenario",      "SCENARIO_BLACKLIST",
    "mutation",   "mutation_type", "TRAIT_BLACKLIST",
    "bionic",     "SPELL",         "skill",
    "body_part"};

auto definitions = json::array();
auto is_defined = false;

/// The options and the names that a new character can have.
auto facts() -> json {
    const auto number = [](const char* const name) { return get_option<int>(name); };
    const auto is_shared = MAP_SHARING::isSharing();
    const auto has_world = world_generator && world_generator->active_world;
    return {
        {"options",
         {{"stat_points", number("INITIAL_STAT_POINTS")},
          {"trait_points", number("INITIAL_TRAIT_POINTS")},
          {"skill_points", number("INITIAL_SKILL_POINTS")},
          {"max_trait_points", number("MAX_TRAIT_POINTS")},
          {"has_cities", number("CITY_SIZE") != 0},
          {"limits_ages", has_world && get_option<bool>("ENFORCE_PROFESSION_AGE_RANGE")},
          {"limits_bionics", get_option<bool>("CBM_SLOTS_ENABLED")},
          {"pools", get_option<std::string>("CHARACTER_POINT_POOLS")},
          {"default_name", get_option<std::string>("DEF_CHAR_NAME")},
          {"fixed_name", is_shared ? json(MAP_SHARING::getUsername()) : json(nullptr)},
          {"is_male", get_option<std::string>("DEF_CHAR_GENDER") == "male"}}},
        {"names", {{"male", Name::generate(true)}, {"female", Name::generate(false)}}},
        {"seed", rng_bits()}};
}

auto define() -> std::expected<void, std::string> {
    if (is_defined) { return {}; }
    const auto answer = calculation::ask("creation.define/1", {{"records", definitions}});
    if (!answer) { return std::unexpected(answer.error()); }
    // The game has told the player of most of them when it loaded the data.
    for (const auto& warning : answer->at("warnings")) {
        DebugLog(DL::Warn, DC::Main) << "New characters: " << warning.get<std::string>();
    }
    is_defined = true;
    return {};
}

auto template_of(const avatar& who, const points_left& points) -> json {
    auto out = std::ostringstream{};
    auto writer = JsonOut(out);
    who.write_template(writer, points);
    return json::parse(out.str());
}

/// `who` has the traits already. Mods hear of those that it did not have before.
auto tell_mods(avatar& who, const std::vector<trait_id>& before) -> void {
    const auto now = who.get_mutations();
    for (const auto& id : now) {
        if (id->lua_callbacks && !std::ranges::contains(before, id)) {
            id->lua_callbacks->call_on_gain(who, id);
        }
    }
    for (const auto& id : before) {
        if (id->lua_callbacks && !std::ranges::contains(now, id)) {
            id->lua_callbacks->call_on_loss(who, id);
        }
    }
}

/// Make `who` of the answer to an act. A roll starts from nothing, everything else from `who`.
auto ask(avatar& who, points_left& points, const json& act) -> std::expected<void, std::string> {
    if (const auto defined = define(); !defined) { return defined; }
    const auto is_new = act.contains("roll");
    auto input = facts();
    input["act"] = act;
    input["template"] = is_new ? template_of(avatar(), points) : template_of(who, points);
    const auto answer = calculation::ask("creation.act/1", input);
    if (!answer) { return std::unexpected(answer.error()); }
    // File templates can omit the character. A server response must contain both parts.
    if (!answer->is_array() || answer->size() != 2 || !answer->front().is_object()
        || !answer->back().is_object() || !answer->back().at("name").is_string()) {
        return std::unexpected("invalid character template");
    }
    const auto before = is_new ? std::vector<trait_id>{} : who.get_mutations();
    auto text = std::istringstream(answer->dump());
    auto reader = JsonIn(text);
    // Read in place because the avatar's parts refer to it. Loading can change the global
    // scenario before a later field fails, so keep the previous draft until the whole read
    // succeeds.
    const auto* scenario = get_scenario();
    auto previous = std::exchange(who, avatar{});
    auto restore = on_out_of_scope([&] {
        who = std::move(previous);
        set_scenario(scenario);
    });
    auto next = is_new ? points_left{} : points;
    who.read_template(reader, next);
    who.set_body();
    if (next.limit != points_left::TRANSFER) { who.recalc_hp(); }
    tell_mods(who, before);
    points = next;
    restore.cancel();
    return {};
}

auto run(avatar& who, points_left& points, const json& act) -> bool {
    auto done = std::expected<void, std::string>{};
    try {
        done = ask(who, points, act);
    } catch (const std::exception& error) { done = std::unexpected(error.what()); }
    if (!done) {
        // The server may have restarted since it received the definitions.
        is_defined = false;
        calculation::tell_player(
            string_format(_("The character could not be made: %s"), done.error()));
    }
    return done.has_value();
}

} // namespace

auto keep_definition(const JsonObject& record) -> void {
    if (!std::ranges::contains(kinds, record.get_string("type"))) { return; }
    auto text = std::istringstream(record.str());
    auto reader = JsonIn(text);
    definitions.push_back(read_json(reader));
    is_defined = false;
}

auto reset_definitions() -> void {
    definitions.clear();
    is_defined = false;
}

auto change(avatar& who, points_left& points, const std::string& act) -> bool {
    return run(who, points, act);
}

auto roll(avatar& who, points_left& points, const roll_options& how) -> bool {
    return run(who, points,
               {{"roll", {{"any_scenario", how.any_scenario}, {"any_name", how.any_name}}}});
}

auto reroll(avatar& who, points_left& points, const std::string& action) -> bool {
    if (action == "REROLL_CHARACTER") {
        roll(who, points, {});
    } else if (action == "REROLL_CHARACTER_WITH_SCENARIO") {
        roll(who, points, {.any_scenario = true});
    } else if (action == "REROLL_APPEARANCE" && points.limit != points_left::TRANSFER) {
        change(who, points, "looks");
    } else {
        return false;
    }
    return true;
}

} // namespace creation
