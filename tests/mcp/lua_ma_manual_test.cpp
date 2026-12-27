#include "action.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "character_martial_arts.h"
#include "debug.h"
#include "engine_client/message_feed.h"
#include "item.h"
#include "itype.h"
#include "map_helpers.h"
#include "martialarts.h"
#include "mcp/lua_use_support.h"
#include "messages.h"
#include "npc.h"
#include "player_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <string>

/// Reading checks for a known style before training. Calling the action itself still costs one
/// charge and announces the style each time, but only adds it once.
TEST_CASE("martial arts manuals teach the reader", "[mcp][lua_iuse][ma_manual]") {
    using namespace lua_use_test;
    auto& you = start_state();
    auto& arts = *you.martial_arts_data;
    const auto restore_arts = restore_on_out_of_scope(arts);
    arts = character_martial_arts{};
    const auto karate = matype_id("style_karate");
    auto& manual = give(you, "test_manual_karate");
    REQUIRE(manual.type->book);
    REQUIRE(manual.type->book->martial_art == karate);
    REQUIRE_FALSE(arts.has_martialart(karate));

    SECTION("finishing a training session teaches the style and rules out another session") {
        set_time(calendar::turn_zero + 12_hours);
        // Enough skill to make the learning roll certain.
        you.set_skill_level(karate->primary_skill, 10 + karate->learn_difficulty);
        REQUIRE(you.read(&manual, true));
        process_activity(you);
        REQUIRE(arts.has_martialart(karate));
        CHECK(said("You learn Karate."));
        CHECK_FALSE(you.read(&manual));
        CHECK(said("You already know all this book has to teach."));
    }

    SECTION("an active tick teaches the style without consuming the book") {
        const auto charges = manual.charges;
        manual.activate();
        manual.type->tick(you, manual, you.bub_pos());
        CHECK(arts.has_martialart(karate));
        CHECK(said("You learn Karate."));
        CHECK(manual.charges == charges);
    }

    SECTION("the first use and a repeat both report one charge") {
        const auto charges = manual.charges;
        for (auto attempt = 0; attempt < 2; ++attempt) {
            CAPTURE(attempt);
            Messages::clear_messages();
            CHECK(use({.who = you, .it = manual, .name = "MA_MANUAL"}) == 1);
            CHECK(manual.charges == charges);
            CHECK(std::ranges::count(arts.get_known_styles(), karate) == 1);
            const auto feed = Messages::feed_since({});
            REQUIRE(feed.size() == 2);
            CHECK(feed[0].type == m_good);
            CHECK(feed[0].text == "You learn Karate.");
            CHECK(feed[1].type == m_info);
            CHECK(feed[1].text == press_x(ACTION_PICK_STYLE) + " to select martial arts style.");
        }
    }

    SECTION("a bad book slot costs nothing and leaves all styles alone") {
        auto& style = manual.type->book->martial_art;
        const auto restore_style = restore_on_out_of_scope(style);
        const auto before = arts.get_known_styles();
        const auto charges = manual.charges;
        auto expected = std::string{};
        SECTION("the ID is unknown") {
            style = matype_id("style_missing_for_test");
            REQUIRE_FALSE(style.is_valid());
        }
        SECTION("the null ID also reports the missing field") {
            style = matype_id::NULL_ID();
            expected =
                "Item 'test_manual_karate' which claims to teach a martial art is missing martial_art";
        }
        const auto error = capture_debugmsg_during([&] {
            CHECK(manual.type->invoke(you, manual, you.bub_pos(), "MA_MANUAL") == 0);
        });
        CHECK(error == expected + "ERROR: Invalid martial art");
        CHECK(arts.get_known_styles() == before);
        CHECK(manual.charges == charges);
    }

    SECTION("an NPC learns silently without teaching the avatar") {
        auto& other = spawn_npc(you.bub_pos() + point(2, 0), "test_talker");
        auto& copy = give(other, "test_manual_karate");
        REQUIRE_FALSE(other.martial_arts_data->has_martialart(karate));
        Messages::clear_messages();
        CHECK(use({.who = other, .it = copy, .name = "MA_MANUAL"}) == 1);
        CHECK(other.martial_arts_data->has_martialart(karate));
        CHECK_FALSE(arts.has_martialart(karate));
        CHECK(Messages::feed_since({}).empty());
    }
}
