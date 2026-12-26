#include "activity_handlers.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "debug.h"
#include "engine_client/message_feed.h"
#include "game_client/client_memory.h"
#include "input.h"
#include "item.h"
#include "item/digital_media.h"
#include "item/iteminfo_query.h"
#include "itype.h"
#include "iuse.h"
#include "json.h"
#include "magic/magic.h"
#include "map/map.h"
#include "map_helpers.h"
#include "mcp/client_screen_support.h"
#include "messages.h"
#include "monster.h"
#include "npc.h"
#include "output.h"
#include "overmap/discovery.h"
#include "overmap/overmapbuffer.h"
#include "player_activity.h"
#include "ret_val.h"
#include "state_helpers.h"
#include "trap.h"
#include "type_id.h"
#include "uistate.h"
#include "vehicle/vehicle.h"
#include "vehicle/vpart_position.h"

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

auto start_state() -> avatar& {
    clear_all_state();
    Messages::clear_messages();
    set_time(calendar::turn_zero + 12_hours);
    return get_avatar();
}

auto give(const std::string& id) -> item& {
    return get_avatar().i_add(item::spawn(itype_id(id), calendar::turn));
}

struct use_options {
    item& tool;
    std::string keys = {};
    tripoint_bub_ms pos = get_avatar().bub_pos();
    /// Runs when the last of the keys is asked for.
    std::function<auto()->void> before_last_key = {};
};

/// Runs the use of a tool that has one, pressing `keys` at its prompts and then cancelling.
auto use(const use_options& opts) -> int {
    const auto screen = client_screen_test::screen_guard{};
    auto reads = std::size_t{0};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto key = reads < opts.keys.size() ? static_cast<int>(opts.keys[reads]) : KEY_ESCAPE;
        if (reads + 1 == opts.keys.size() && opts.before_last_key) { opts.before_last_key(); }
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
        auto hidden = overmap_notes::discovery(buffer);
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
                    hidden.set(pos, false);
                    if (buffer.is_explored(pos)) { buffer.toggle_explored(pos); }
                }
            }
        }
        REQUIRE_FALSE(hidden.commit().refused);
        for (const auto& place : places) {
            buffer.ter_set(center + place, oter_id("test_special_args_a"));
        }
        uistate.overmap_highlighted_omts.clear();
    }
    laid_places(const laid_places&) = delete;
    auto operator=(const laid_places&) -> laid_places& = delete;
    ~laid_places() {
        auto& buffer = ACTIVE_OVERMAP_BUFFER;
        auto restored = overmap_notes::discovery(buffer);
        for (const auto& [pos, square] : before) {
            buffer.ter_set(pos, square.terrain);
            restored.set(pos, square.seen);
            if (buffer.is_explored(pos) != square.explored) { buffer.toggle_explored(pos); }
        }
        restored.commit();
    }
};

auto is_seen(const tripoint_rel_omt& place) -> bool {
    return ACTIVE_OVERMAP_BUFFER.seen(get_avatar().abs_omt_pos() + place);
}

constexpr auto near_place = tripoint_rel_omt(1, 0, 0);
constexpr auto far_place = tripoint_rel_omt(0, 4, 0);
constexpr auto outside = tripoint_rel_omt(5, 0, 0);

auto last_message() -> std::string {
    const auto messages = Messages::feed_since({});
    return messages.empty() ? std::string{} : messages.back().text;
}

/// Puts the avatar on a horse.
auto ride() -> void {
    auto& you = get_avatar();
    you.mount_creature(spawn_test_monster("mon_horse", you.bub_pos() + point(1, 0)));
    REQUIRE(you.is_mounted());
}

/// How much of the field that the test items emit lies around the avatar.
auto fumes_around() -> int {
    auto sum = 0;
    for (const auto& tile : get_map().points_in_radius(get_avatar().bub_pos(), 3)) {
        sum += get_map().get_field_intensity(tile, field_type_id("test_fd_nonflammable"));
    }
    return sum;
}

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

namespace {

struct genome_scan {
    item& tool;
    /// The keys after the direction, for the menu that asks for storage.
    std::string keys = {};
};

/// Scans a new monster east of the avatar until the tool gets a sample or refuses to look for one.
auto scan_genome(const genome_scan& opts) -> monster& {
    clear_creatures();
    auto& you = get_avatar();
    auto& target = spawn_test_monster("mon_test_genome", you.bub_pos() + point_east);
    for (auto tries = 0; tries < 60 && target.get_value("genome_scanned") != "true"; ++tries) {
        const auto moves = you.get_moves();
        const auto used = use({.tool = opts.tool, .keys = "l" + opts.keys});
        if (used == 0) { break; }
        CHECK(used == 3);
        CHECK(you.get_moves() == moves - 70);
    }
    return target;
}

auto progress_of(const item& sample) -> int {
    return sample.get_var("specimen_sample_progress", 0);
}

auto type_of(const item& sample) -> std::string { return sample.get_var("specimen_sample"); }

/// A complete sample of the small test dog.
auto put_complete_sample(item& storage) -> void {
    auto sample = item::spawn("digital_genome_sample");
    sample->set_var("specimen_sample", "mon_test_genome");
    sample->set_var("specimen_sample_progress", "2");
    sample->set_var("specimen_name", "test genome dog");
    storage.put_in(std::move(sample));
}

} // namespace

/// The first scan asks where to keep the sample, and later ones go on with it. A copied tool scans
/// the same way.
TEST_CASE("a genome sampler completes a sample", "[iuse][lua][genome]") {
    auto& you = start_state();
    you.set_skill_level(skill_id("firstaid"), 10);
    auto& tool = give("test_genome_sampler");
    tool.charges = 100;
    scan_genome({.tool = tool});
    CHECK(digital_genome_samples(you).empty());

    auto& first = give("test_genome_storage");
    auto& second = give("test_genome_storage");
    auto& target = scan_genome({.tool = tool, .keys = "2"});
    REQUIRE(digital_genome_samples(you).size() == 1);
    const auto& sample = *digital_genome_samples(you).front();
    CHECK(first.contents.num_item_stacks() + second.contents.num_item_stacks() == 1);
    CHECK(type_of(sample) == "mon_test_genome");
    CHECK(progress_of(sample) == 1);
    CHECK(you.get_known_monsters().contains(mtype_id("mon_test_genome")));

    // The same animal gives no second sample.
    for (auto tries = 0; tries < 60 && use({.tool = tool, .keys = "l"}) != 0; ++tries) {}
    CHECK(target.get_value("genome_scanned") == "true");
    CHECK(progress_of(sample) == 1);

    auto& copied = give("test_genome_sampler_copied");
    copied.charges = 100;
    scan_genome({.tool = copied});
    CHECK(progress_of(sample) == 2);
    scan_genome({.tool = copied});
    CHECK(progress_of(sample) == 2);
    CHECK(digital_genome_samples(you).size() == 1);
}

/// Without power, a target or storage nothing happens, not even a jab.
TEST_CASE("a genome sampler refuses for free", "[iuse][lua][genome]") {
    auto& you = start_state();
    auto& tool = give("test_genome_sampler");
    auto& storage = give("test_genome_storage");
    auto& target = spawn_test_monster("mon_test_genome", you.bub_pos() + point_east);
    const auto moves = you.get_moves();
    const auto hp = target.get_hp();

    tool.charges = 2;
    CHECK(use({.tool = tool, .keys = "l1"}) == 0);
    tool.charges = 100;
    CHECK(use({.tool = tool}) == 0);
    CHECK(use({.tool = tool, .keys = "h"}) == 0);
    CHECK(use({.tool = tool, .keys = "l"}) == 0);
    auto taken = detached_ptr<item>{};
    CHECK(use({.tool = tool, .keys = "l1", .before_last_key = [&] { taken = storage.detach(); }})
          == 0);
    CHECK(you.get_moves() == moves);
    CHECK(target.get_hp() == hp);
}

/// A copy is a sample of its own: research changes the chosen one only.
TEST_CASE("a genome workstation copies and upgrades a sample", "[iuse][lua][genome]") {
    auto& you = start_state();
    auto& tool = give("test_genome_workstation");
    tool.charges = 100;
    CHECK(use({.tool = tool}) == 0);
    auto& first = give("test_genome_storage");
    put_complete_sample(first);
    auto& second = give("test_genome_storage");

    CHECK(use({.tool = tool, .keys = "1"}) == 0);
    CHECK(use({.tool = tool, .keys = "1e"}) == 0);
    CHECK(use({.tool = tool, .keys = "1i"}) == 0);
    CHECK(use({.tool = tool, .keys = "1c1"}) == 4);
    REQUIRE(second.contents.num_item_stacks() == 1);
    CHECK(type_of(second.contents.front()) == "mon_test_genome");
    // Every device has the file now.
    CHECK(use({.tool = tool, .keys = "1c1"}) == 0);

    you.i_add(item::spawn(itype_id("biomaterial"), calendar::turn, 100));
    you.i_add(item::spawn(itype_id("mutagen"), calendar::turn, 100));
    CHECK(use({.tool = tool, .keys = "1iN"}) == 0);
    const auto& chosen = *digital_genome_samples(you).front();
    const auto& other =
        &chosen == &first.contents.front() ? second.contents.front() : first.contents.front();
    auto tries = 0;
    while (type_of(chosen) == "mon_test_genome" && tries < 90) {
        CHECK(use({.tool = tool, .keys = "1iY"}) == 4);
        ++tries;
    }
    CHECK(type_of(chosen) == "mon_test_genome_upgraded");
    CHECK(progress_of(chosen) == 3);
    CHECK(type_of(other) == "mon_test_genome");
    CHECK(you.charges_of(itype_id("biomaterial")) == 100 - tries);
    CHECK(you.charges_of(itype_id("mutagen")) == 100 - tries);
}

/// The cast keeps the level, the certainty and the price that the item gives it, and the item.
TEST_CASE("an item casts its spell", "[iuse][lua][magic]") {
    auto& you = start_state();
    const auto casts = [&](const std::string& id) {
        you.cancel_activity();
        you.set_primary_weapon(item::spawn(itype_id(id), calendar::turn));
        CHECK(use({.tool = you.primary_weapon()}) == 0);
        return you.has_activity(activity_id("ACT_SPELLCASTING"));
    };

    // Another wand like the wielded one is no help.
    auto& carried = give("test_spell_wand");
    use({.tool = carried});
    CHECK_FALSE(you.has_activity(activity_id("ACT_SPELLCASTING")));
    REQUIRE(casts("test_spell_wand"));
    CHECK(you.activity->name == "test_spell_pew");
    CHECK(you.activity->values == std::vector<int>{3, 1, 0});
    // Half as long again as the 100 moves of the spell, as the wand is no focus for magic.
    CHECK(you.activity->moves_total == 150);
    REQUIRE(you.activity->targets.size() == 1);
    CHECK(&*you.activity->targets.front() == &you.primary_weapon());

    you.magic->set_mana(0);
    CHECK_FALSE(casts("test_spell_wand_draining"));
    you.magic->set_mana(100);
    REQUIRE(casts("test_spell_wand_draining"));
    CHECK(you.activity->values == std::vector<int>{3, 1, 1});

    CHECK_FALSE(casts("test_spell_ring"));
    CHECK(you.primary_weapon().info_string(iteminfo_query::all).contains("at level 2"));
}

/// A new spell takes as long as it is hard, and one that the reader knows as long as they choose.
/// The color of the book tells what it still teaches.
TEST_CASE("a spellbook teaches the chosen spell", "[iuse][lua][magic]") {
    auto& you = start_state();
    you.magic = pimpl<known_magic>();
    const auto pew = spell_id("test_spell_pew");
    const auto lava = spell_id("test_spell_lava");
    auto& book = give("test_spell_book");
    const auto reads = [&](const std::string& keys) {
        you.cancel_activity();
        CHECK(use({.tool = book, .keys = keys}) == 0);
        return you.has_activity(activity_id("ACT_STUDY_SPELL"));
    };

    CHECK(book.color_in_inventory(you) == c_light_blue);
    CHECK_FALSE(reads(""));
    REQUIRE(reads("2"));
    CHECK(you.activity->name == "test_spell_lava");
    CHECK(you.activity->str_values == std::vector<std::string>{"", "learn"});
    CHECK(you.activity->moves_total == you.magic->time_to_learn_spell(you, lava));

    you.magic->learn_spell(pew, you, true);
    you.magic->learn_spell(lava, you, true);
    CHECK(book.color_in_inventory(you) == c_yellow);
    CHECK_FALSE(reads("1"));
    REQUIRE(reads("11"));
    CHECK(you.activity->name == "test_spell_pew");
    CHECK(you.activity->str_values == std::vector<std::string>{"", "study"});
    CHECK(you.activity->moves_total == to_moves<int>(30_minutes));
    REQUIRE(reads("16"));
    CHECK(you.activity->str_values == std::vector<std::string>{"gain_level", "study"});

    you.magic->get_spell(pew).set_level(pew->max_level);
    // A spell at its highest level gets no key, so the first key now picks the other one, and the
    // second chooses how long to study it.
    REQUIRE(reads("11"));
    CHECK(you.activity->name == "test_spell_lava");
    you.add_effect(efftype_id("blind"), 1_hours);
    CHECK_FALSE(reads("11"));
    you.remove_effect(efftype_id("blind"));
    // The refusal above was for the blindness.
    REQUIRE(reads("11"));
    you.magic->get_spell(lava).set_level(lava->max_level);
    CHECK_FALSE(reads("11"));
    you.magic = pimpl<known_magic>();
}

/// The middle of a wide trap lies further away than the chosen tile, and its edge is another trap.
TEST_CASE("a wide trap covers the tiles around its middle", "[iuse][lua][trap]") {
    auto& you = start_state();
    auto& here = get_map();
    const auto id = GENERATE("test_wide_trap_kit", "test_wide_trap_kit_copied");
    CAPTURE(id);
    auto& kit = give(id);
    const auto middle = you.bub_pos() + point(2, 0);
    const auto traps = [&](const std::string& type) {
        const auto tiles = here.points_in_radius(you.bub_pos(), 4);
        return std::ranges::count_if(tiles, [&](const tripoint_bub_ms& tile) {
            return here.tr_at(tile).id == trap_str_id(type);
        });
    };

    CHECK(use({.tool = kit}) == 0);
    here.ter_set(middle, ter_id("t_test_indestructible_wall"));
    CHECK(use({.tool = kit, .keys = "l"}) == 0);
    CHECK(traps("tr_test_wide") == 0);
    CHECK(traps("tr_test_edge") == 0);

    here.ter_set(middle, ter_id("t_dirt"));
    you.set_moves(100);
    CHECK(use({.tool = kit, .keys = "l"}) == 1);
    CHECK(you.get_moves() == 60);
    CHECK(here.tr_at(middle).id == trap_str_id("tr_test_wide"));
    CHECK(traps("tr_test_edge") == 8);
    CHECK(you.knows_trap(middle));
    CHECK(you.knows_trap(middle + point(1, 1)));

    // The next kit finds the traps of the first one.
    CHECK(use({.tool = give(id), .keys = "l"}) == 0);
    CHECK(traps("tr_test_edge") == 8);
}

TEST_CASE("a trap needs a fitting tile", "[iuse][lua][trap]") {
    auto& you = start_state();
    auto& here = get_map();
    auto& wire = give("test_wire_kit");
    const auto tile = you.bub_pos() + point(1, 0);
    const auto wall = ter_id("t_test_indestructible_wall");
    const auto is_set = [&] { return here.tr_at(tile).id == trap_str_id("tr_test_edge"); };

    here.ter_set(tile + point(0, -1), wall);
    here.ter_set(tile + point(1, 1), wall);
    CHECK(use({.tool = wire, .keys = "l"}) == 0);
    CHECK_FALSE(is_set());

    here.ter_set(tile + point(0, 1), wall);
    you.set_underwater(true);
    CHECK(use({.tool = wire, .keys = "l"}) == 0);
    you.set_underwater(false);
    // The tile of the user.
    CHECK(use({.tool = wire, .keys = "."}) == 0);
    CHECK_FALSE(is_set());

    // A trap that nobody saw goes off, and stays the only one.
    here.trap_set(tile, trap_str_id("tr_test_snare_light"));
    REQUIRE_FALSE(you.knows_trap(tile));
    CHECK(use({.tool = wire, .keys = "l"}) == 0);
    CHECK(you.has_effect(efftype_id("lightsnare")));
    CHECK_FALSE(is_set());

    here.remove_trap(tile);
    CHECK(use({.tool = wire, .keys = "l"}) == 1);
    CHECK(is_set());
}

TEST_CASE("a trap can need some terrain beside it", "[iuse][lua][trap]") {
    auto& you = start_state();
    auto& here = get_map();
    auto& snare = give("test_snare_kit");
    const auto tile = you.bub_pos() + point(1, 0);
    CHECK(use({.tool = snare, .keys = "l"}) == 0);
    CHECK(here.tr_at(tile).is_null());

    here.ter_set(tile + point(1, 1), ter_id("t_test_indestructible_wall"));
    CHECK(use({.tool = snare, .keys = "l"}) == 1);
    CHECK(here.tr_at(tile).id == trap_str_id("tr_test_edge"));
}

TEST_CASE("nobody lays a trap or unfolds a vehicle from a mount", "[iuse][lua][trap][vehicle]") {
    start_state();
    auto& snare = give("test_wide_trap_kit");
    auto& folded = give("test_folded_vehicle");
    give("test_pipe");
    ride();

    CHECK(use({.tool = snare, .keys = "l"}) == 0);
    CHECK(last_message() == "You can't do that while mounted.");
    CHECK(use({.tool = folded}) == 0);
    CHECK(last_message() == "You cannot do that while mounted.");
    CHECK(get_map().get_vehicles().empty());
}

/// The game does not look into `bury`, so the use reports what nobody reads there.
TEST_CASE("a wrong `bury` of a trap is reported", "[iuse][lua][trap]") {
    const auto& mine = itype_id("test_mine_kit")->use_methods.begin()->second;
    const auto report_for = [&](const std::string& options) {
        return capture_debugmsg_during([&] {
            // In a list, because the text of an object is lost if nothing follows it.
            auto stream = std::istringstream(R"([{"type": "place_trap", )" + options + "}]");
            auto jsin = JsonIn(stream);
            jsin.start_array();
            const auto actor = mine.get_actor_ptr()->clone();
            actor->load(jsin.get_object());
            actor->finalize(itype_id("test_mine_kit"));
        });
    };
    CHECK(report_for(R"("bury_question": "Bury?", "bury": {"moves": 70, "//": "note"})").empty());
    CHECK_THAT(report_for(R"("bury_question": "Bury?", "bury": {"mooves": 70})"),
               Catch::Contains("bury has no option 'mooves'"));
    CHECK_THAT(report_for(R"("bury": {"moves": 70})"),
               Catch::Contains("bury has no effect without bury_question"));
}

/// Who has no shovel is not asked, and who does not answer leaves the trap in the open.
TEST_CASE("a trap can be buried", "[iuse][lua][trap]") {
    auto& you = start_state();
    auto& here = get_map();
    auto& mine = give("test_mine_kit");
    const auto tile = you.bub_pos() + point(1, 0);
    here.ter_set(tile, ter_id("t_dirt"));
    const auto places = [&](const std::string& keys) {
        here.remove_trap(tile);
        you.set_moves(100);
        CHECK(use({.tool = mine, .keys = keys}) == 1);
        return here.tr_at(tile).id.str();
    };

    CHECK(places("lY") == "tr_test_edge");
    CHECK(you.get_moves() == 0);
    give("test_digger");
    CHECK(places("l") == "tr_test_edge");
    CHECK(places("lN") == "tr_test_edge");
    CHECK(places("lY") == "tr_test_snare_light");
    CHECK(you.get_moves() == 30);
    CHECK(you.knows_trap(tile));

    // Nobody digs in a floor.
    here.ter_set(tile, ter_id("t_floor"));
    CHECK(places("lY") == "tr_test_edge");
}

TEST_CASE("a folded vehicle takes its place on the map", "[iuse][lua][vehicle]") {
    auto& you = start_state();
    auto& here = get_map();
    auto& folded = give("test_folded_vehicle");
    auto& other = give("test_folded_vehicle");
    const auto vehicle_here = [&]() -> vehicle* {
        return veh_pointer_or_null(here.veh_at(you.bub_pos()));
    };

    CHECK(use({.tool = folded}) == 0);
    CHECK(vehicle_here() == nullptr);

    give("test_pipe");
    you.set_moves(100);
    CHECK(use({.tool = folded}) == 1);
    CHECK(you.get_moves() == 40);
    auto* const veh = vehicle_here();
    REQUIRE(veh != nullptr);
    CHECK(veh->type == vproto_id("test_unfolded_vehicle"));
    CHECK(veh->tags.contains("convertible"));
    CHECK(veh->tags.contains("convertible:test_folded_vehicle"));
    CHECK(veh->fuel_left(itype_id("battery")) > 0);
    CHECK(you.in_vehicle);

    // The first one is in the way of the second.
    CHECK(use({.tool = other}) == 0);
    CHECK(here.get_vehicles().size() == 1);

    here.unboard_vehicle(you.bub_pos());
    clear_vehicles();
    you.set_underwater(true);
    CHECK(use({.tool = other}) == 0);
    you.set_underwater(false);
    CHECK(vehicle_here() == nullptr);
}

/// A stack emits for each of its charges only if its JSON says so, and a source listed twice emits
/// once.
TEST_CASE("fumes grow with the charges of an item", "[iuse][lua][emit]") {
    auto& you = start_state();
    const auto fumes_of = [&](const std::string& id) {
        clear_fields(you.bub_pos().z());
        auto pills = item::spawn(itype_id(id), calendar::turn, 3);
        CHECK(use({.tool = *pills}) == 1);
        return fumes_around();
    };
    CHECK(fumes_of("test_fuming_pill") == 3);
    CHECK(fumes_of("test_fuming_pill_alike") == 1);
}

/// The item breaks: nothing of it reaches the ground.
TEST_CASE("an item emits when it is dropped", "[iuse][lua][emit]") {
    auto& you = start_state();
    REQUIRE(fumes_around() == 0);
    put_into_vehicle_or_drop(
        you, item_drop_reason::deliberate,
        item::spawn(itype_id("test_fuming_vial"), calendar::turn, 3), you.bub_pos());
    CHECK(fumes_around() == 3);
    CHECK(get_map().i_at(you.bub_pos()).empty());
}

/// A use that counts charges is an error on an item without them, and then counts none.
TEST_CASE("an item without charges cannot scale its fumes", "[iuse][lua][emit]") {
    const auto* const emits = itype_id("test_fuming_pill")->get_use("emit_actor");
    REQUIRE(emits != nullptr);
    const auto report_for = [&](const std::string& id) {
        return capture_debugmsg_during([&] {
            emits->get_actor_ptr()->clone()->finalize(itype_id(id));
        });
    };
    CHECK(report_for("test_fuming_pill").empty());
    CHECK_THAT(report_for("test_pipe"), Catch::Contains("scale_qty"));
}

/// The options of an item come before what its type says, and only the used item starts to count.
TEST_CASE("a timer counts down once somebody starts it", "[iuse][lua][countdown]") {
    auto& you = start_state();
    const auto use_of = [](const std::string& id) -> const use_function& {
        return *itype_id(id)->get_use("countdown");
    };
    auto& timer = give("test_timer");
    auto& other = give("test_timer");
    auto& plain = give("test_timer_plain");

    CHECK(use({.tool = timer}) == 0);
    CHECK(timer.is_active());
    CHECK(timer.get_counter() == 7);
    CHECK_FALSE(other.is_active());
    CHECK_FALSE(use_of("test_timer").can_call(you, timer, false, you.bub_pos()).success());
    CHECK(use_of("test_timer").can_call(you, other, false, you.bub_pos()).success());

    timer.set_counter(3);
    use({.tool = timer});
    CHECK(timer.get_counter() == 3);

    use({.tool = plain});
    CHECK(plain.get_counter() == 5);

    CHECK(use_of("test_timer").get_name() == "Arm the test timer");
    CHECK(use_of("test_timer_copied").get_name() == "Arm the test timer");
    CHECK(use_of("test_timer_plain").get_name() == "Start the test timer");
    CHECK(use_of("test_timer").activatable());

    // The description goes on with what happens at the end.
    auto lines = std::vector<iteminfo>{};
    use_of("test_timer").dump_info(other, lines);
    REQUIRE(lines.size() == 3);
    CHECK(lines[0].sName == "Countdown: ");
    CHECK(lines[0].sValue == "7");
    CHECK(lines[1].sName == "Note: ending");
}

/// The user hears of an item they hold, and its noise is a sound for everybody.
TEST_CASE("an active item makes noise by itself", "[iuse][lua][sound]") {
    auto& you = start_state();
    auto& sounds_made = get_map().m_sound_cache.sounds_this_turn;
    const auto tick = [&](item& it) {
        sounds_made = 0;
        Messages::clear_messages();
        const auto& uses = it.type->use_methods;
        CHECK(uses.begin()->second.call(you, it, true, you.bub_pos()) == 0);
        return last_message();
    };

    auto& loud = give("test_hummer");
    CHECK(tick(loud) == "The test hummer hums.");
    CHECK(sounds_made == 1);
    CHECK_FALSE(loud.type->use_methods.begin()->second.activatable());

    CHECK(tick(give("test_hummer_quiet")) == "The quiet test hummer shakes.");
    CHECK(sounds_made == 0);

    const auto lying = item::spawn(itype_id("test_hummer"), calendar::turn);
    CHECK(tick(*lying).empty());
    CHECK(sounds_made == 1);
}
