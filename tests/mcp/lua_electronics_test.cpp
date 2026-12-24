#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "debug.h"
#include "engine_client/message_feed.h"
#include "flag.h"
#include "game.h"
#include "game_client/client_memory.h"
#include "input.h"
#include "item.h"
#include "item/digital_media.h"
#include "itype.h"
#include "json.h"
#include "map/map.h"
#include "map_helpers.h"
#include "mcp/client_screen_support.h"
#include "messages.h"
#include "monster.h"
#include "morale_types.h"
#include "npc.h"
#include "options_helpers.h"
#include "overmap/overmap.h"
#include "overmap/overmapbuffer.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "sounds.h"
#include "state_helpers.h"
#include "type_id.h"
#include "ui.h"
#include "weather/weather.h"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <ranges>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr auto confirm = static_cast<int>('\n');

auto give(Character& who, const std::string& id) -> item& {
    auto det = item::spawn(itype_id(id), calendar::turn, item::default_charges_tag{});
    auto& it = *det;
    who.i_add(std::move(det));
    return it;
}

/// What the screen shows, without spaces.
auto screen_text() -> std::string {
    auto text = std::string{};
    for (const auto& cell : game_client::memory::snapshot().cells) {
        for (const auto ch : cell.text) {
            if (ch != ' ') { text += ch; }
        }
    }
    return text;
}

/// The screens at all prompts of the last `use`.
auto shown = std::string{};

/// Runs the only use of the item, pressing `keys` at its prompts and then cancelling.
auto use(Character& who, item& it, const std::vector<int>& keys = {}) -> int {
    const auto screen = client_screen_test::screen_guard{};
    auto reads = std::size_t{0};
    shown.clear();
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        shown += screen_text();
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
    return get_avatar();
}

auto photos_in(item& camera) -> nlohmann::json {
    const auto album = find_camera_photo_collection(camera);
    REQUIRE(album);
    return nlohmann::json::parse(album->get().get_var("CAMERA_EXTENDED_PHOTOS"));
}

const auto old_photo = std::string(
    R"([{"quality":3,"name":"an old friend","description":"This is a photo of an old friend."}])");

/// The photo and its writer as the C++ camera had them, before Lua took over. They make the text
/// that saves of that time hold.
struct extended_photo_def: public JsonSerializer {
    int quality;
    std::string name;
    std::string description;

    extended_photo_def(const int quality, std::string name, std::string description)
        : quality(quality),
          name(std::move(name)),
          description(std::move(description)) {}

    auto serialize(JsonOut& jsout) const -> void override {
        jsout.start_object();
        jsout.member("quality", quality);
        jsout.member("name", name);
        jsout.member("description", description);
        jsout.end_object();
    }
};

auto item_write_extended_photos(
    item& it, const std::vector<extended_photo_def>& extended_photos, const std::string& var_name)
    -> void {
    auto extended_photos_data = std::ostringstream{};
    auto json = JsonOut(extended_photos_data);
    json.write(extended_photos);
    it.set_var(var_name, extended_photos_data.str());
}

/// Photos with what the C++ camera put in its texts: colors, lines, quotes and letters beyond
/// ASCII.
auto cpp_photos() -> std::vector<extended_photo_def> {
    return {
        {5, "a photo of Test Photographer",
         "This is a photo of <color_light_blue>Test Photographer</color>.  Test Photographer is standing on "
         "<color_brown>grass</color>.\n\nThis photo was taken "
         "<color_dark_gray>outside</color>.\nIn the background you can see a "
         "<color_green>field</color>."},
        {0, "a \"quiet\" caf\u00e9",
         "A sign with graffiti \"back\\slash\" and a caf\u00e9.\n\nThe photo was taken on "
         "<color_light_blue>Year 1, Spring, day 1 12:00:00 PM</color>."}};
}

const auto cpp_photo_text = std::string(
    R"([{"quality":5,"name":"a photo of Test Photographer","description":"This is a photo of <color_light_blue>Test Photographer</color>.  Test Photographer is standing on <color_brown>grass</color>.\n\nThis photo was taken <color_dark_gray>outside</color>.\nIn the background you can see a <color_green>field</color>."},{"quality":0,"name":"a \"quiet\" café","description":"A sign with graffiti \"back\\slash\" and a café.\n\nThe photo was taken on <color_light_blue>Year 1, Spring, day 1 12:00:00 PM</color>."}])");

/// Whether the photos from `first` on are those of `cpp_photos`, with all their fields and no more.
auto check_cpp_photos(const nlohmann::json& photos, const std::size_t first) -> void {
    const auto expected = nlohmann::json::parse(cpp_photo_text);
    REQUIRE(photos.size() >= first + expected.size());
    CHECK(photos[first] == expected[0]);
    CHECK(photos[first + 1] == expected[1]);
}

/// Takes away the towers that the avatar receives, and gives them back when the test ends. Towers
/// of the overmap of the avatar go away even if they are too far off.
auto silence_radio() -> on_out_of_scope {
    auto& buffer = get_active_overmapbuffer();
    auto overmaps = std::set<overmap*>{buffer.get_om_global(get_avatar().abs_omt_pos()).om};
    for (const auto& station : buffer.find_all_radio_stations()) {
        overmaps.insert(&buffer.get(project_to<coords::om>(station.abs_sm_pos)));
    }
    auto silenced = std::vector<std::pair<overmap*, std::vector<radio_tower>>>{};
    for (auto* const om : overmaps) { silenced.emplace_back(om, std::exchange(om->radios, {})); }
    return on_out_of_scope([silenced = std::move(silenced)]() {
        for (const auto& [om, towers] : silenced) { om->radios = towers; }
    });
}

/// Whether the last `count` messages contain `text`.
auto has_message(const std::string& text, const std::size_t count = 1) -> bool {
    // The message log of the tests only has a feed.
    const auto feed = Messages::feed_since({});
    const auto older = feed.size() - std::min(count, feed.size());
    return std::ranges::any_of(feed | std::views::drop(older), [&](const auto& message) {
        return message.text.contains(text);
    });
}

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
    CHECK(photos[0]["name"].get<std::string>().contains(you.name));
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
    const auto restore = silence_radio();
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
    // The only person nearby is not picked without asking.
    const auto asks = override_option("AUTOSELECT_SINGLE_VALID_TARGET", "false");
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
    // The game keeps a removed monster until the end of the turn.
    g->cleanup_dead();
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

/// The album of a camera from before Lua, under both of its names, loads, shows and stays unchanged
/// when a photo is added.
TEST_CASE("photos that the C++ camera saved stay", "[iuse][lua][camera][save]") {
    const auto* const variable = GENERATE("CAMERA_EXTENDED_PHOTOS", "CAMERA_NPC_PHOTOS");
    CAPTURE(variable);
    auto& you = start_state();
    // The photos call the avatar by this name.
    const auto old_name = restore_on_out_of_scope<std::string>(you.name);
    you.name = "Test Photographer";
    auto& camera = give(you, "test_camera");
    item_write_extended_photos(camera_photo_collection(camera), cpp_photos(), variable);
    REQUIRE(camera_photo_collection(camera).get_var(variable) == cpp_photo_text);

    const auto error = capture_debugmsg_during([&]() {
        CHECK(use(you, camera, {'l', confirm}) == 5);
        CHECK(shown.contains("aphotoofYou[exceptional]"));
        CHECK(shown.contains("a\"quiet\"caf\u00e9[awful]"));
        CHECK(shown.contains("Inthebackgroundyoucanseeafield."));
        CHECK_FALSE(shown.contains("<color"));
        CHECK(use(you, camera, {'l', KEY_DOWN, confirm}) == 5);
        CHECK(shown.contains("\"back\\slash\""));
        CHECK(camera_photo_collection(camera).get_var(variable) == cpp_photo_text);

        CHECK(use(you, camera, {'t', confirm}) == 5);
    });

    CHECK(error == "");
    const auto photos = photos_in(camera);
    CHECK(photos.size() == 3);
    check_cpp_photos(photos, 0);
    CHECK_FALSE(camera_photo_collection(camera).has_var("CAMERA_NPC_PHOTOS"));
}

/// Readers from before Lua kept photos in a variable of their own. They load, show, and stay in
/// front of those that a memory card adds.
TEST_CASE("photos that the C++ reader saved stay", "[iuse][lua][reader][save]") {
    auto& you = start_state();
    // The photos call the avatar by this name.
    const auto old_name = restore_on_out_of_scope<std::string>(you.name);
    you.name = "Test Photographer";
    auto& reader = give(you, "test_reader");
    item_write_extended_photos(reader, cpp_photos(), "EIPC_EXTENDED_PHOTOS");
    REQUIRE(reader.get_var("EIPC_EXTENDED_PHOTOS") == cpp_photo_text);
    auto& card = give(you, "test_sd_card");
    card.set_flag(flag_MC_HAS_DATA);
    item_write_extended_photos(card, {{3, "an old friend", "A friend."}}, "MC_EXTENDED_PHOTOS");

    const auto error = capture_debugmsg_during([&]() {
        CHECK(use(you, reader, {'l', confirm}) == 1);
        CHECK(shown.contains("aphotoofYou[exceptional]"));
        CHECK(shown.contains("Inthebackgroundyoucanseeafield."));
        CHECK(reader.get_var("EIPC_EXTENDED_PHOTOS") == cpp_photo_text);

        CHECK(use(you, reader, {'w', confirm}) == 1);
    });

    CHECK(error == "");
    const auto photos = nlohmann::json::parse(reader.get_var("EIPC_EXTENDED_PHOTOS"));
    REQUIRE(photos.size() == 3);
    check_cpp_photos(photos, 0);
    CHECK(photos[2]["name"] == "an old friend");
}

/// A noise emitter turns on only with power, sounds an alarm each turn, and turns off again.
TEST_CASE("a noise emitter makes noise until it is turned off", "[iuse][lua]") {
    auto& you = start_state();
    auto& empty = give(you, "test_noise_emitter");
    empty.charges = 0;
    use(you, empty);
    CHECK(has_message("It's dead."));
    CHECK(empty.typeId() == itype_id("test_noise_emitter"));
    CHECK_FALSE(empty.is_active());

    auto& emitter = give(you, "test_noise_emitter");
    CHECK(use(you, emitter) == 1);
    CHECK(emitter.typeId() == itype_id("noise_emitter_on"));
    CHECK(emitter.is_active());
    CHECK(empty.typeId() == itype_id("test_noise_emitter"));

    auto& noisy = give(you, "test_noise_emitter_on");
    noisy.activate();
    sounds::reset_sounds();
    noisy.type->tick(you, noisy, you.bub_pos());
    const auto& heard = get_map().m_sound_cache.sound_instances;
    REQUIRE(heard.size() == 1);
    CHECK(heard.front().sound.description == "KXSHHHHRRCRKLKKK!");
    CHECK(heard.front().sound.category == sounds::sound_t::alarm);
    CHECK(heard.front().sound.origin == you.bub_pos());

    CHECK(use(you, noisy) == 1);
    CHECK(noisy.typeId() == itype_id("noise_emitter"));
    CHECK_FALSE(noisy.is_active());
}

/// The mask talks once a minute and tells how long its charge lasts: 5 charges of 60 turns.
TEST_CASE("a talking mask advertises once a minute", "[iuse][lua]") {
    auto& you = start_state();
    auto& mask = give(you, "test_talking_mask");
    mask.ammo_set(itype_id("battery"), 5);
    CHECK(use(you, mask) == 0);
    CHECK(has_message("Your shift ends in 5 minutes"));

    mask.activate();
    const auto& heard = get_map().m_sound_cache.sound_instances;
    sounds::reset_sounds();
    mask.type->tick(you, mask, you.bub_pos());
    REQUIRE(heard.size() == 1);
    CHECK(heard.front().sound.id == "speech");
    CHECK(heard.front().sound.category == sounds::sound_t::alarm);

    sounds::reset_sounds();
    calendar::turn += 30_seconds;
    mask.type->tick(you, mask, you.bub_pos());
    CHECK(heard.empty());
}

/// The antenna needs a running radio, carried or on the same tile, that receives its station.
TEST_CASE("an antenna points to the station of the radio", "[iuse][lua][radio]") {
    auto& you = start_state();
    auto& antenna = give(you, "test_antenna");
    const auto place = get_active_overmapbuffer().get_om_global(you.abs_omt_pos());
    auto& towers = place.om->radios;
    const auto restore = silence_radio();
    auto tower = radio_tower(
        project_to<coords::sm>(place.local.xy()) + point(0, -10), 100, "test broadcast");
    tower.frequency = 10;
    towers.push_back(tower);

    CHECK(use(you, antenna) == 0);
    CHECK(has_message("Must have an active radio"));

    const auto is_carried = GENERATE(true, false);
    CAPTURE(is_carried);
    auto spawned = item::spawn("radio_on");
    auto& radio = *spawned;
    if (is_carried) {
        you.i_add(std::move(spawned));
    } else {
        get_map().add_item(you.bub_pos(), std::move(spawned));
    }
    radio.frequency = 11;
    CHECK(use(you, antenna) == 0);
    CHECK(has_message("You can't find the direction"));

    radio.frequency = 10;
    CHECK(use(you, antenna) == 1);
    CHECK(has_message("The signal seems strongest to the north."));
}

/// Taking apart asks first and works on the bundle that was used, not on an equal one. A bundle
/// that nobody carries stays whole.
TEST_CASE("a bundle is taken apart by its use", "[iuse][lua]") {
    auto& you = start_state();
    auto& other = give(you, "test_rock_bundle");
    other.set_var("test_content", "other");
    auto& bundle = give(you, "test_rock_bundle");

    CHECK(use(you, bundle, {'N'}) == 0);
    CHECK_FALSE(static_cast<bool>(*you.activity));

    auto loose = item::spawn("test_rock_bundle");
    CHECK(use(you, *loose, {'Y'}) == 0);
    CHECK_FALSE(static_cast<bool>(*you.activity));

    CHECK(use(you, bundle, {'Y'}) == 0);
    REQUIRE(you.activity->id() == activity_id("ACT_DISASSEMBLE"));
    process_activity(you);
    const auto left = you.items_with([](const item& it) {
        return it.typeId() == itype_id("test_rock_bundle");
    });
    REQUIRE(left.size() == 1);
    CHECK(left.front()->get_var("test_content") == "other");
}

/// A device with several sensors names each reading. One that is only a thermometer names itself.
TEST_CASE("weather devices tell what they measure", "[iuse][lua]") {
    auto& you = start_state();
    auto& station = give(you, "test_weather_station");
    const auto place = get_active_overmapbuffer().get_om_global(you.abs_omt_pos());
    auto& towers = place.om->radios;
    const auto restore = silence_radio();
    const auto temperature = print_temperature(get_weather().get_temperature(you.abs_pos()));
    const auto moves = you.moves;

    station.frequency = 10;
    CHECK(use(you, station) == 0);
    CHECK(has_message("Temperature: " + temperature + ".", 5));
    CHECK(has_message("Relative Humidity: ", 5));
    CHECK(has_message("Pressure: ", 5));
    CHECK(has_message("Wind: ", 5));
    CHECK(has_message("Feels like: ", 5));
    CHECK_FALSE(has_message("Automatic weather report", 5));

    auto tower =
        radio_tower(project_to<coords::sm>(place.local.xy()), 100, "", radio_type::WEATHER_RADIO);
    tower.frequency = 10;
    towers.push_back(tower);
    CHECK(use(you, station) == 0);
    CHECK(has_message("Automatic weather report", 5));

    CHECK(use(you, give(you, "thermometer")) == 0);
    CHECK(has_message("thermometer reads " + temperature + "."));
    CHECK(you.moves == moves);
}

/// A use that starts while another menu waits for an answer has a prompt of its own. The first menu
/// then takes its answer as usual.
TEST_CASE("a use leaves an open menu alone", "[iuse][lua]") {
    auto& you = start_state();
    auto& counter = give(you, "test_geiger_counter");
    const auto moves = you.moves;
    const auto cancels = GENERATE(true, false);
    CAPTURE(cancels);
    const auto keys =
        cancels ? std::vector<int>{KEY_ESCAPE, KEY_DOWN, confirm}
                : std::vector<int>{KEY_DOWN, confirm, KEY_DOWN, confirm};
    const auto screen = client_screen_test::screen_guard{};
    auto reads = std::size_t{0};
    auto used = -1;
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        if (used == -1) {
            used = -2;
            used = counter.type->invoke(you, counter, you.bub_pos());
        }
        REQUIRE(reads < keys.size());
        return input_event(keys[reads++], input_event_t::keyboard);
    });
    const auto choice = uilist("Open menu", {"first", "second"});
    game_client::memory::set_input_provider({});

    CHECK(used == (cancels ? 0 : 1));
    CHECK(you.moves == (cancels ? moves : moves - 100));
    CHECK(static_cast<int>(choice) == 1);
    CHECK(reads == keys.size());
}
