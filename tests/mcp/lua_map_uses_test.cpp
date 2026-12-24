#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "game_client/client_memory.h"
#include "input.h"
#include "item.h"
#include "item/iteminfo_query.h"
#include "itype.h"
#include "mcp/client_screen_support.h"
#include "npc.h"
#include "output.h"
#include "overmap/overmapbuffer.h"
#include "ret_val.h"
#include "state_helpers.h"
#include "type_id.h"
#include "uistate.h"

#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

auto start_state() -> avatar& {
    clear_all_state();
    calendar::turn = calendar::turn_zero + 12_hours;
    return get_avatar();
}

auto give(const std::string& id) -> item& {
    return get_avatar().i_add(item::spawn(itype_id(id), calendar::turn));
}

struct use_options {
    item& tool;
    std::string keys = {};
    tripoint_bub_ms pos = get_avatar().bub_pos();
};

/// Runs the use of a tool that has one, pressing `keys` at its prompts and then cancelling.
auto use(const use_options& opts) -> int {
    const auto screen = client_screen_test::screen_guard{};
    auto reads = std::size_t{0};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto key = reads < opts.keys.size() ? static_cast<int>(opts.keys[reads]) : KEY_ESCAPE;
        REQUIRE(++reads < opts.keys.size() + 10);
        auto event = input_event(key, input_event_t::keyboard);
        if (key >= ' ') { event.text = std::string(1, key); }
        return event;
    });
    const auto& methods = opts.tool.type->use_methods;
    REQUIRE(methods.size() == 1);
    const auto used =
        opts.tool.type->invoke(get_avatar(), opts.tool, opts.pos, methods.begin()->first);
    game_client::memory::set_input_provider({});
    return used;
}

/// Empty squares that nobody has seen around the avatar, on every level, and test places at some of
/// them. Puts back what was there.
struct laid_places {
    struct square {
        oter_id terrain;
        bool seen = false;
        bool explored = false;
    };
    std::map<tripoint_abs_omt, square> before;
    restore_on_out_of_scope<std::set<tripoint_abs_omt>> highlights{
        uistate.overmap_highlighted_omts};

    explicit laid_places(const std::vector<tripoint_rel_omt>& places) {
        constexpr auto radius = 5;
        auto& buffer = ACTIVE_OVERMAP_BUFFER;
        const auto center = get_avatar().abs_omt_pos();
        for (auto z = -OVERMAP_DEPTH; z <= OVERMAP_HEIGHT; ++z) {
            for (auto x = -radius; x <= radius; ++x) {
                for (auto y = -radius; y <= radius; ++y) {
                    const auto pos = tripoint_abs_omt(center.x() + x, center.y() + y, z);
                    before.emplace(
                        pos,
                        square{.terrain = buffer.ter(pos),
                               .seen = buffer.seen(pos),
                               .explored = buffer.is_explored(pos)});
                    buffer.ter_set(pos, oter_id("field"));
                    buffer.set_seen(pos, false);
                    if (buffer.is_explored(pos)) { buffer.toggle_explored(pos); }
                }
            }
        }
        for (const auto& place : places) {
            buffer.ter_set(center + place, oter_id("test_special_args_a"));
        }
        uistate.overmap_highlighted_omts.clear();
    }
    laid_places(const laid_places&) = delete;
    auto operator=(const laid_places&) -> laid_places& = delete;
    ~laid_places() {
        auto& buffer = ACTIVE_OVERMAP_BUFFER;
        for (const auto& [pos, square] : before) {
            buffer.ter_set(pos, square.terrain);
            buffer.set_seen(pos, square.seen);
            if (buffer.is_explored(pos) != square.explored) { buffer.toggle_explored(pos); }
        }
    }
};

auto is_seen(const tripoint_rel_omt& place) -> bool {
    return ACTIVE_OVERMAP_BUFFER.seen(get_avatar().abs_omt_pos() + place);
}

constexpr auto near_place = tripoint_rel_omt(1, 0, 0);
constexpr auto far_place = tripoint_rel_omt(0, 4, 0);
constexpr auto outside = tripoint_rel_omt(5, 0, 0);

} // namespace

/// The first reading reveals the places within the radius, a later one only lists them. A map of
/// the same type is still new.
TEST_CASE("a map reveals its places once", "[iuse][lua][overmap]") {
    auto& you = start_state();
    const auto places = laid_places({near_place, far_place, outside});
    auto& map = give("test_reveal_map");
    auto& other = give("test_reveal_map");
    const auto& highlighted = uistate.overmap_highlighted_omts;
    const auto here = you.abs_omt_pos();

    CHECK(
        use({
            .tool = map,
        })
        == 0);
    CHECK(is_seen(near_place));
    CHECK(is_seen(far_place));
    CHECK_FALSE(is_seen(outside));
    CHECK(map.already_used_by_player(you));
    CHECK_FALSE(other.already_used_by_player(you));
    CHECK(highlighted.empty());

    ACTIVE_OVERMAP_BUFFER.set_seen(here + near_place, false);
    use({.tool = map, .keys = "1c"});
    CHECK_FALSE(is_seen(near_place));
    CHECK(highlighted == std::set{here + near_place, here + far_place});

    use({
        .tool = other,
    });
    CHECK(is_seen(near_place));
    CHECK(highlighted.empty());

    ACTIVE_OVERMAP_BUFFER.toggle_explored(here + near_place);
    use({.tool = map, .keys = "1"});
    CHECK(highlighted == std::set{here + far_place});
}

/// Where a map was found stays its center, and what it reveals may be more than it lists.
TEST_CASE("a map keeps the place it was found at", "[iuse][lua][overmap]") {
    auto& you = start_state();
    const auto places = laid_places({near_place, outside});
    auto& map = give("test_reveal_map_hidden");
    map.set_var("reveal_map_center_omt", you.abs_omt_pos() + tripoint_rel_omt(4, 0, 0));
    use({.tool = map, .keys = "1"});
    CHECK(is_seen(near_place));
    CHECK(is_seen(outside));
    CHECK(uistate.overmap_highlighted_omts.empty());
    CHECK(map.already_used_by_player(you));
}

/// The dark hides a map, but does not use it up.
TEST_CASE("nobody reads a map in the dark", "[iuse][lua][overmap]") {
    auto& you = start_state();
    const auto places = laid_places({near_place});
    you.add_effect(efftype_id("blind"), 1_hours);
    auto& map = give("test_reveal_map");
    use({
        .tool = map,
    });
    CHECK_FALSE(is_seen(near_place));
    CHECK_FALSE(map.already_used_by_player(you));
}

/// One charge for the search and three for each place. Too few reveal nothing and cost only the
/// search.
TEST_CASE("a locator takes charges for each place", "[iuse][lua][overmap]") {
    start_state();
    const auto places = laid_places({near_place, far_place, outside});
    auto& gps = give("test_gps");
    const auto search = [&](const std::string& query) {
        return use({.tool = gps, .keys = query + "\n"});
    };

    gps.charges = 5;
    CHECK(search("te") == 0);
    CHECK(search("test_no_such_place") == 1);
    CHECK(search("field") == 1);
    CHECK(search("test_special_args") == 1);
    CHECK_FALSE(is_seen(near_place));

    gps.charges = 6;
    CHECK(search("test_special_args") == 7);
    CHECK(is_seen(near_place));
    CHECK(is_seen(far_place));
    CHECK_FALSE(is_seen(outside));
    CHECK(uistate.overmap_highlighted_omts.empty());

    const auto lines = gps.info_string(iteminfo_query::all);
    CHECK(lines.contains("(3.00)"));
}

/// The charges of a UPS count instead of its own.
TEST_CASE("a locator with a UPS looks at its charges", "[iuse][lua][overmap]") {
    auto& you = start_state();
    const auto places = laid_places({near_place});
    auto& gps = give("test_gps_ups");
    gps.charges = 100;
    const auto search = use_options{.tool = gps, .keys = "test_special_args\n"};
    CHECK(use(search) == 1);
    CHECK_FALSE(is_seen(near_place));
    you.i_add(item::spawn(itype_id("UPS_off"), calendar::turn, 500));
    CHECK(use(search) == 4);
    CHECK(is_seen(near_place));
}

TEST_CASE("a prospecting pick finds rock nearby", "[iuse][lua][overmap]") {
    auto& you = start_state();
    const auto places = laid_places({});
    const auto below = tripoint_rel_omt(1, 0, -2);
    const auto too_far = tripoint_rel_omt(2, 0, -2);
    for (const auto& place : {below, too_far}) {
        ACTIVE_OVERMAP_BUFFER.ter_set(you.abs_omt_pos() + place, oter_id("empty_rock"));
    }
    auto& pick = give("test_prospect_pick");
    CHECK(
        use({
            .tool = pick,
        })
        == 0);
    CHECK(is_seen(below));
    CHECK_FALSE(is_seen(too_far));

    ACTIVE_OVERMAP_BUFFER.set_seen(you.abs_omt_pos() + below, false);
    you.set_underwater(true);
    CHECK(
        use({
            .tool = pick,
        })
        == 0);
    CHECK_FALSE(is_seen(below));
    you.set_underwater(false);
}
