#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "debug.h"
#include "flag.h"
#include "game.h"
#include "game_client/client_memory.h"
#include "input.h"
#include "item.h"
#include "item/digital_media.h"
#include "itype.h"
#include "map_helpers.h"
#include "mcp/client_screen_support.h"
#include "monster.h"
#include "morale_types.h"
#include "npc.h"
#include "overmap/overmap.h"
#include "overmap/overmapbuffer.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"

#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

constexpr auto confirm = static_cast<int>('\n');

auto give(Character& who, const std::string& id) -> item& {
    auto det = item::spawn(itype_id(id), calendar::turn, item::default_charges_tag{});
    auto& it = *det;
    who.i_add(std::move(det));
    return it;
}

/// Runs the only use of the item, pressing `keys` at its prompts and then cancelling.
auto use(Character& who, item& it, const std::vector<int>& keys = {}) -> int {
    const auto screen = client_screen_test::screen_guard{};
    auto reads = std::size_t{0};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto key = reads < keys.size() ? keys[reads] : KEY_ESCAPE;
        REQUIRE(++reads < keys.size() + 20);
        return input_event(key, input_event_t::keyboard);
    });
    const auto used = it.type->invoke(*who.as_player(), it, who.bub_pos());
    game_client::memory::set_input_provider({});
    return used;
}

/// The avatar outside at noon on an empty map.
auto start_state() -> avatar& {
    clear_all_state();
    calendar::turn = calendar::turn_zero + 12_hours;
    auto& you = get_avatar();
    you.name = "Test Photographer";
    return you;
}

auto photos_in(item& camera) -> nlohmann::json {
    const auto album = find_camera_photo_collection(camera);
    REQUIRE(album);
    return nlohmann::json::parse(album->get().get_var("CAMERA_EXTENDED_PHOTOS"));
}

const auto old_photo = std::string(
    R"([{"quality":3,"name":"an old friend","description":"This is a photo of an old friend."}])");

} // namespace

/// A photo of the own tile is a selfie. It is saved in the format that earlier versions read.
TEST_CASE("a selfie is saved with the camera", "[iuse][lua][camera]") {
    auto& you = start_state();
    auto& camera = give(you, "test_camera");
    const auto moves = you.moves;

    CHECK(use(you, camera, {'t', confirm}) == 5);

    CHECK(you.moves == moves - 50);
    const auto photos = photos_in(camera);
    REQUIRE(photos.size() == 1);
    CHECK(photos[0].size() == 3);
    CHECK(photos[0]["quality"] == 5);
    CHECK(photos[0]["name"].get<std::string>().contains("Test Photographer"));
    const auto text = photos[0]["description"].get<std::string>();
    CHECK(text.starts_with("This is a photo of "));
    CHECK(text.contains("is standing on "));
    CHECK(text.contains("'s appearance:"));
    CHECK(text.contains("The photo was taken on "));
}

/// Leaving the view for the aim takes no photo, charge or time.
TEST_CASE("cancelling the aim takes no photo", "[iuse][lua][camera]") {
    auto& you = start_state();
    auto& camera = give(you, "test_camera");
    const auto moves = you.moves;

    CHECK(use(you, camera, {'t'}) == 0);
    CHECK(use(you, camera) == 0);

    CHECK(you.moves == moves);
    CHECK_FALSE(find_camera_photo_collection(camera));
}

/// Two monsters of the same type are both on the photo and share one entry in the collection, which
/// keeps the better quality.
TEST_CASE("two equal monsters share an entry of the collection", "[iuse][lua][camera]") {
    auto& you = start_state();
    auto& camera = give(you, "test_camera");
    const auto here = you.bub_pos();
    spawn_test_monster("mon_test_robot", here + point(2, 0));
    spawn_test_monster("mon_test_robot", here + point(2, 1));
    camera_photo_collection(camera).set_var("CAMERA_MONSTER_PHOTOS", ",mon_test_robot,1,");

    CHECK(use(you, camera, {'t', KEY_RIGHT, KEY_RIGHT, confirm}) == 5);

    auto& album = camera_photo_collection(camera);
    CHECK(album.get_var("CAMERA_MONSTER_PHOTOS") == ",mon_test_robot,5,");
    CHECK(you.get_known_monsters().contains(mtype_id("mon_test_robot")));
    const auto name = photos_in(camera)[0]["name"].get<std::string>();
    CHECK(name.find("test robot") != name.rfind("test robot"));
}

/// Photos of old versions come before the new one, and their variable goes away.
TEST_CASE("a new photo keeps the photos of an old save", "[iuse][lua][camera]") {
    auto& you = start_state();
    auto& camera = give(you, "test_camera");
    camera_photo_collection(camera).set_var("CAMERA_NPC_PHOTOS", old_photo);

    CHECK(use(you, camera, {'t', confirm}) == 5);

    const auto photos = photos_in(camera);
    REQUIRE(photos.size() == 2);
    CHECK(photos[0]["name"] == "an old friend");
    CHECK(photos[0]["quality"] == 3);
    CHECK_FALSE(camera_photo_collection(camera).has_var("CAMERA_NPC_PHOTOS"));
}

/// A broken album is reported and stays as it is.
TEST_CASE("a new photo does not overwrite a broken album", "[iuse][lua][camera]") {
    auto& you = start_state();
    auto& camera = give(you, "test_camera");
    camera_photo_collection(camera).set_var("CAMERA_EXTENDED_PHOTOS", "[{\"quality\":");

    const auto error = capture_debugmsg_during([&]() { use(you, camera, {'t', confirm}); });

    CHECK(error.contains("Error reading photos"));
    CHECK(camera_photo_collection(camera).get_var("CAMERA_EXTENDED_PHOTOS") == "[{\"quality\":");
}

/// Photos lift the mood once in ten minutes, but never that of a psychopath.
TEST_CASE("looking at photos lifts the mood once in a while", "[iuse][lua][camera]") {
    auto& you = start_state();
    auto& camera = give(you, "test_camera");
    camera_photo_collection(camera).set_var("CAMERA_EXTENDED_PHOTOS", old_photo);
    const auto look = std::vector<int>{'l', confirm};

    CHECK(use(you, camera, look) == 5);
    const auto first = you.get_morale(MORALE_PHOTOS);
    CHECK(first >= 15);
    CHECK(first <= 30);
    use(you, camera, look);
    CHECK(you.get_morale(MORALE_PHOTOS) == first);

    calendar::turn += 10_minutes;
    you.rem_morale(MORALE_PHOTOS);
    use(you, camera, look);
    CHECK(you.get_morale(MORALE_PHOTOS) >= 15);

    calendar::turn += 10_minutes;
    you.rem_morale(MORALE_PHOTOS);
    you.toggle_trait(trait_id("PSYCHOPATH"));
    use(you, camera, look);
    CHECK(you.get_morale(MORALE_PHOTOS) == 0);
}

/// Old memory cards hold photos and monsters in variables. The reader adds them to its own and
/// keeps the better quality of each monster.
TEST_CASE("a reader takes over the photos of an old card", "[iuse][lua][reader]") {
    auto& you = start_state();
    auto& reader = give(you, "test_reader");
    reader.set_var("EINK_MONSTER_PHOTOS", ",mon_test_robot,2,mon_test_bash,4,");
    auto& card = give(you, "test_sd_card");
    card.set_flag(flag_MC_HAS_DATA);
    card.set_var("MC_EXTENDED_PHOTOS", old_photo);
    card.set_var("MC_MONSTER_PHOTOS", ",mon_test_robot,5,mon_test_bash,1,mon_test_stab,0,");

    CHECK(use(you, reader, {'w'}) == 1);
    CHECK_FALSE(reader.has_var("EIPC_EXTENDED_PHOTOS"));

    CHECK(use(you, reader, {'w', confirm}) == 1);

    CHECK(reader.get_var("EINK_MONSTER_PHOTOS")
          == ",mon_test_robot,5,mon_test_bash,4,mon_test_stab,0,");
    const auto photos = nlohmann::json::parse(reader.get_var("EIPC_EXTENDED_PHOTOS"));
    REQUIRE(photos.size() == 1);
    CHECK(photos[0]["name"] == "an old friend");
    CHECK(card.has_var("MC_EXTENDED_PHOTOS"));
}

/// Deletes the chosen one of two equal files, and only if the player agrees.
TEST_CASE("a reader deletes only the chosen file", "[iuse][lua][reader]") {
    auto& you = start_state();
    auto& reader = give(you, "test_reader");
    reader.put_in(item::spawn("test_digital_instruction"));
    reader.put_in(item::spawn("test_digital_instruction"));
    const auto files = reader.contents.all_items_top();
    REQUIRE(files.size() == 2);
    files[0]->set_var("test_content", "first");
    files[1]->set_var("test_content", "second");

    CHECK(use(you, reader, {'f', KEY_DOWN, confirm, 'd', 'N'}) == 1);
    CHECK(reader.contents.num_item_stacks() == 2);

    CHECK(use(you, reader, {'f', KEY_DOWN, confirm, 'd', 'Y'}) == 1);
    REQUIRE(reader.contents.num_item_stacks() == 1);
    CHECK(reader.contents.front().get_var("test_content") == "first");
}

/// A scan goes to the next higher frequency, and from the highest to the lowest. Two towers can
/// share a frequency.
TEST_CASE("a radio scans the frequencies in a circle", "[iuse][lua][radio]") {
    auto& you = start_state();
    auto& radio = give(you, "test_radio_on");
    const auto place = get_active_overmapbuffer().get_om_global(you.abs_omt_pos());
    auto& towers = place.om->radios;
    const auto old_towers = towers;
    const auto restore = on_out_of_scope([&]() { towers = old_towers; });
    towers.clear();
    radio.frequency = 7;
    CHECK(use(you, radio, {confirm}) == 1);
    CHECK(radio.frequency == 7);

    for (const auto frequency : {30, 10, 10}) {
        auto tower = radio_tower(project_to<coords::sm>(place.local.xy()), 100, "test broadcast");
        tower.frequency = frequency;
        towers.push_back(tower);
    }
    use(you, radio, {confirm});
    CHECK(radio.frequency == 10);
    use(you, radio, {confirm});
    CHECK(radio.frequency == 30);
    use(you, radio, {confirm});
    CHECK(radio.frequency == 10);
}

/// A music player gives its music only to the one who carries it, and turns into the item without
/// the suffix.
TEST_CASE("a music player plays for its owner", "[iuse][lua]") {
    auto& you = start_state();
    auto& player = give(you, "test_mp3_on");
    player.activate();

    player.type->tick(you, player, you.bub_pos());
    CHECK(you.get_morale(MORALE_MUSIC) > 0);

    you.rem_morale(MORALE_MUSIC);
    auto loose = item::spawn("test_mp3_on");
    loose->type->tick(you, *loose, you.bub_pos());
    CHECK(you.get_morale(MORALE_MUSIC) == 0);

    CHECK(use(you, player) == 1);
    CHECK(player.typeId() == itype_id("test_mp3"));
    CHECK_FALSE(player.is_active());
}

/// A scan takes a second. Leaving the menu or the choice of a person takes nothing.
TEST_CASE("a cancelled radiation scan takes no time", "[iuse][lua]") {
    auto& you = start_state();
    auto& counter = give(you, "test_geiger_counter");
    const auto moves = you.moves;

    CHECK(use(you, counter) == 0);
    CHECK(use(you, counter, {confirm}) == 0);
    CHECK(you.moves == moves);

    CHECK(use(you, counter, {KEY_DOWN, confirm}) == 1);
    CHECK(you.moves == moves - 100);
}

/// Electric cuffs spend charge only when they move, and open when they are empty.
TEST_CASE("electric cuffs guard until they are empty", "[iuse][lua]") {
    auto& you = start_state();
    auto& cuffs = give(you, "test_electric_cuffs");
    cuffs.activate();
    cuffs.set_flag(flag_NO_UNWIELD);
    const auto here = you.bub_pos();

    cuffs.type->tick(you, cuffs, here);
    CHECK(cuffs.charges == 2950);
    cuffs.type->tick(you, cuffs, here);
    CHECK(cuffs.charges == 2950);
    cuffs.type->tick(you, cuffs, here + point_east);
    CHECK(cuffs.charges == 2900);
    CHECK(cuffs.get_var("HANDCUFFS_X", 0) == here.x() + 1);
    CHECK(cuffs.is_active());

    cuffs.charges = 0;
    cuffs.type->tick(you, cuffs, here);
    CHECK_FALSE(cuffs.is_active());
}

/// Choosing no game starts nothing. The activity works on the console that was used, not on an
/// equal one.
TEST_CASE("a game console keeps the player busy", "[iuse][lua]") {
    auto& you = start_state();
    give(you, "test_portable_game");
    auto& console = give(you, "test_portable_game");

    CHECK(use(you, console) == 0);
    CHECK_FALSE(static_cast<bool>(*you.activity));

    CHECK(use(you, console, {KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN, confirm}) == 0);
    REQUIRE(you.activity->id() == activity_id("ACT_GAME"));
    CHECK(you.activity->moves_total == to_moves<int>(15_minutes));
    REQUIRE(you.activity->targets.size() == 1);
    CHECK(&*you.activity->targets.front() == &console);

    you.cancel_activity();
    console.charges = 14;
    use(you, console, {KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN, KEY_DOWN, confirm});
    CHECK_FALSE(static_cast<bool>(*you.activity));
}

/// The player picks one of two equal robots. The activity forgets it when it is gone.
TEST_CASE("a robot is taken over by choice", "[iuse][lua][robot]") {
    auto& you = start_state();
    auto& controller = give(you, "test_robot_controller");
    you.int_cur = 20;
    you.set_skill_level(skill_id("computer"), 10);
    spawn_test_monster("mon_test_robot", you.bub_pos() + point(3, 0));
    auto& second = spawn_test_monster("mon_test_robot", you.bub_pos() + point(4, 0));

    CHECK(use(you, controller, {confirm}) == 1);
    CHECK_FALSE(static_cast<bool>(*you.activity));

    CHECK(use(you, controller, {confirm, KEY_DOWN, confirm}) == 1);
    REQUIRE(you.activity->id() == activity_id("ACT_ROBOT_CONTROL"));
    CHECK(you.activity->moves_total == 700);
    REQUIRE(you.activity->monsters.size() == 1);
    CHECK(you.activity->monsters.front().lock().get() == &second);

    g->remove_zombie(second);
    CHECK(you.activity->monsters.front().expired());
}

/// Only robots that follow the player obey.
TEST_CASE("friendly robots change between passive and combat mode", "[iuse][lua][robot]") {
    auto& you = start_state();
    auto& controller = give(you, "test_robot_controller");
    auto& enemy = spawn_test_monster("mon_test_robot", you.bub_pos() + point(3, 0));
    const auto docile = efftype_id("docile");

    CHECK(use(you, controller, {KEY_DOWN, confirm}) == 0);

    auto& ally = spawn_test_monster("mon_test_robot", you.bub_pos() + point(4, 0));
    ally.friendly = -1;
    CHECK(use(you, controller, {KEY_DOWN, confirm}) == 1);
    CHECK(ally.has_effect(docile));
    CHECK_FALSE(enemy.has_effect(docile));
    CHECK(use(you, controller, {KEY_DOWN, KEY_DOWN, confirm}) == 1);
    CHECK_FALSE(ally.has_effect(docile));
}
