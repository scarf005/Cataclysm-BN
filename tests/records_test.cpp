#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "engine_client/message_feed.h"
#include "event/event.h"
#include "event/event_bus.h"
#include "event/records.h"
#include "filesystem.h"
#include "game.h"
#include "json.h"
#include "messages.h"
#include "mutation.h"
#include "state_helpers.h"
#include "type_id.h"
#include "world.h"

#include <algorithm>
#include <sstream>
#include <string>

namespace {

auto kill_zombie() -> void {
    g->events().send<event_type::character_kills_monster>(g->u.getID(), mtype_id("mon_zombie"));
}

/// The members that the records write into a save.
auto written() -> std::string {
    auto out = std::ostringstream{};
    auto save = JsonOut(out);
    save.start_object();
    records::write(save);
    save.member("after", 1);
    save.end_object();
    return out.str();
}

} // namespace

/// The save has the events of BN's trackers, and a loaded game goes on from them.
TEST_CASE("records_outlive_a_save", "[stats]") {
    clear_all_state();
    records::clear();
    g->events().send<event_type::game_start>(g->u.getID());
    kill_zombie();
    const auto saved = written();
    CHECK(saved.find("\"mon_zombie\"") != std::string::npos);
    CHECK(saved.find("\"achievement_kill_zombie\"") != std::string::npos);

    kill_zombie();
    CHECK(written() != saved);

    auto in = std::istringstream(saved);
    auto reader = JsonIn(in);
    const auto members = reader.get_object();
    members.allow_omitted_members();
    records::load(members);
    CHECK(written() == saved);
}

/// A long turn sends its events before they grow into a request that exp-server refuses.
TEST_CASE("many_events_of_one_turn_do_not_pile_up", "[stats]") {
    clear_all_state();
    records::clear();
    g->events().send<event_type::game_start>(g->u.getID());
    Messages::clear_messages();
    for (auto kills = 0; kills < 1000; ++kills) { kill_zombie(); }
    CHECK(Messages::size() > 0);
}

/// The player hears of an achievement once, when the turn's events are sent.
TEST_CASE("the_player_hears_of_an_achievement", "[stats]") {
    clear_all_state();
    records::clear();
    g->events().send<event_type::game_start>(g->u.getID());
    records::flush();
    Messages::clear_messages();
    kill_zombie();
    CHECK(Messages::size() == 0);
    records::flush();
    const auto heard = [] {
        return std::ranges::count_if(Messages::feed_since({}), [](const auto& message) {
            return message.text.find("One Down, Billions to Go") != std::string::npos;
        });
    };
    CHECK(heard() == 1);
    kill_zombie();
    records::flush();
    CHECK(heard() == 1);
}

/// An older version reads the log and may add lines to it, which must not be lost.
TEST_CASE("the_log_stays_readable_for_an_older_version", "[stats]") {
    clear_all_state();
    records::clear();
    records::remember("portal_survived");
    const auto saved = records::save();
    CHECK(saved.log.starts_with("| "));
    CHECK(std::ranges::count(saved.log, '\n') == std::ranges::count(saved.lines, '\n'));

    const auto older = saved.log + "| today | field | Slept.\n";
    records::clear();
    records::load_files({.log = older, .lines = saved.lines});
    CHECK(records::save().log == older);
    records::clear();
    records::load_files({.log = older});
    CHECK(records::save().log == older);
}

/// A damaged file costs what cannot be read. The game goes on and keeps the original.
TEST_CASE("a_damaged_file_does_not_end_the_game", "[stats]") {
    clear_all_state();
    const auto kept = [] {
        return get_files_from_path(".damaged-", g->get_active_world()->info->folder_path());
    };
    for (const auto& file : kept()) { remove_file(file); }
    records::clear();
    records::load_files(
        {.log = "| 1 | field | caf\xe9\n",
         .lines = "{\"turn\n",
         .diary = R"({"owner":"Ann","pages":[{"text":"one","turn":1},{"text":"tw)"});
    const auto& saved = records::save();
    CHECK(saved.log == "| 1 | field | caf\uFFFD\n");
    CHECK(saved.diary.find("\"one\"") != std::string::npos);
    CHECK(kept().size() == 3);
}

/// The reader of BN takes comments and tabs in a string. A mod may have both.
TEST_CASE("a_definition_may_be_loose_json", "[stats]") {
    auto in = std::istringstream(
        "{ // a comment\n\"type\": \"score\", \"id\": \"loose\", \"description\": \"two\twords: %s\", "
        "\"statistic\": \"num_avatar_kills\" }");
    auto reader = JsonIn(in);
    const auto definition = reader.get_object();
    definition.allow_omitted_members();
    CHECK_NOTHROW(records::load_definition(definition));
    CHECK_NOTHROW(records::check_definitions());
}

/// Mods call these from Lua.
TEST_CASE("a_mutation_tells_its_memorial_messages", "[stats]") {
    const auto& categories = mutation_category_trait::get_all();
    REQUIRE_FALSE(categories.empty());
    for (const auto& [id, category] : categories) {
        CAPTURE(id.str());
        CHECK_FALSE(category.memorial_message_male().empty());
        CHECK_FALSE(category.memorial_message_female().empty());
    }
}
