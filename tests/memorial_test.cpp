#include "avatar.h"
#include "catch/catch.hpp"
#include "character_id.h"
#include "event/event.h"
#include "event/event_bus.h"
#include "event/record_texts.h"
#include "event/records.h"
#include "game.h"
#include "game/bodypart.h"
#include "mutation.h"
#include "player_helpers.h"
#include "pldata.h"
#include "state_helpers.h"
#include "type_id.h"
#include "utils/string_utils.h"

#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

/// The sentences that exp-server adds to the log for one event, in the words of the engine.
template <event_type Type, typename... Args>
void check_memorial(event_bus& b, const std::string& ref, Args... args) {
    CAPTURE(io::enum_to_string(Type));
    records::clear();
    b.send(cata::event::make<Type>(args...));

    auto lines = std::vector<std::string>{};
    for (const auto& line : string_split(records::save().lines, '\n')) {
        if (line.empty()) { continue; }
        lines.push_back(records::text_of(nlohmann::json::parse(line).at("what")));
    }
    CHECK(lines == string_split(ref, '\n'));
}

TEST_CASE("memorials") {
    clear_all_state();
    event_bus& b = g->events();

    character_id ch = g->u.getID();
    std::string u_name = g->u.name;
    character_id ch2 = character_id(ch.get_value() + 1);
    mutagen_technique mutagen = mutagen_technique::injected_purifier;
    mtype_id mon("mon_zombie_kevlar_2");
    efftype_id eff("onfire");
    itype_id it("marloss_seed");
    trait_id mut("CARNIVORE");
    trait_id mut2("SAPROPHAGE");
    bionic_id cbm("bio_alarm");

    check_memorial<event_type::activates_artifact>(b, "Activated the art_name.", ch, "art_name");

    check_memorial<event_type::activates_mininuke>(b, "Activated a mininuke.", ch);

    check_memorial<event_type::administers_mutagen>(b, "Injected purifier.", ch, mutagen);

    check_memorial<event_type::angers_amigara_horrors>(b, "Angered a group of amigara horrors!");

    check_memorial<event_type::awakes_dark_wyrms>(b, "Awoke a group of dark wyrms!");

    check_memorial<event_type::becomes_wanted>(b, "Became wanted by the police!", ch);

    check_memorial<
        event_type::broken_bone_mends>(b, "Broken right arm began to mend.", ch, bp_arm_r);

    check_memorial<
        event_type::buries_corpse>(b, "You buried monster_name.", ch, mon, "monster_name");

    check_memorial<event_type::causes_resonance_cascade>(b, "Caused a resonance cascade.");

    check_memorial<event_type::character_gains_effect>(b, "Caught on fire.", ch, eff);

    check_memorial<event_type::character_kills_character>(
        b,
        "Killed an innocent person, victim_name, in cold blood and felt terrible "
        "afterwards.",
        ch, ch2, "victim_name");

    check_memorial<event_type::character_kills_monster>(b, "Killed a Kevlar hulk.", ch, mon);

    check_memorial<event_type::character_loses_effect>(b, "Put out the fire.", ch, eff);

    check_memorial<
        event_type::character_triggers_trap>(b, "Fell in a pit.", ch, trap_str_id("tr_pit"));

    check_memorial<event_type::consumes_marloss_item>(b, "Consumed a Marloss seed.", ch, it);

    check_memorial<event_type::crosses_marloss_threshold>(b, "Opened the Marloss Gateway.", ch);

    check_memorial<event_type::crosses_mutation_threshold>(
        b, "Became one with the bears.", ch, mutation_category_id("URSINE"));

    check_memorial<event_type::crosses_mycus_threshold>(b, "Became one with the Mycus.", ch);

    check_memorial<event_type::dermatik_eggs_hatch>(b, "Dermatik eggs hatched.", ch);

    check_memorial<event_type::dermatik_eggs_injected>(b, "Injected with dermatik eggs.", ch);

    check_memorial<event_type::destroys_triffid_grove>(b, "Destroyed a triffid grove.");

    check_memorial<event_type::dies_from_asthma_attack>(b, "Succumbed to an asthma attack.", ch);

    check_memorial<event_type::dies_from_drug_overdose>(b, "Died of a drug overdose.", ch, eff);

    check_memorial<event_type::dies_of_infection>(b, "Succumbed to the infection.", ch);

    check_memorial<event_type::dies_of_starvation>(b, "Died of starvation.", ch);

    check_memorial<event_type::dies_of_thirst>(b, "Died of thirst.", ch);

    check_memorial<event_type::digs_into_lava>(b, "Dug a shaft into lava.");

    check_memorial<event_type::disarms_nuke>(b, "Disarmed a nuclear missile.");

    check_memorial<event_type::eats_sewage>(b, "Ate a sewage sample.");

    check_memorial<event_type::evolves_mutation>(
        b, "'Carnivore' mutation turned into 'Saprophage'", ch, mut, mut2);

    check_memorial<event_type::exhumes_grave>(b, "Exhumed a grave.", ch);

    check_memorial<
        event_type::fails_to_install_cbm>(b, "Failed install of bionic: Alarm System.", ch, cbm);

    check_memorial<
        event_type::fails_to_remove_cbm>(b, "Failed to remove bionic: Alarm System.", ch, cbm);

    check_memorial<event_type::falls_asleep_from_exhaustion>(b, "Succumbed to lack of sleep.", ch);

    check_memorial<event_type::fuel_tank_explodes>(
        b, "The fuel tank of the vehicle_name exploded!", "vehicle_name");

    check_memorial<event_type::gains_addiction>(
        b, "Became addicted to alcohol.", ch, addiction_type_id("alcohol"));

    check_memorial<event_type::gains_mutation>(b, "Gained the mutation 'Carnivore'.", ch, mut);

    check_memorial<event_type::gains_skill_level>(
        b, "Reached skill level 8 in Driving.", ch, skill_id("driving"), 8);

    check_memorial<event_type::game_over>(
        b, u_name + " was killed.\nLast words: last_words", false, "last_words");

    check_memorial<
        event_type::game_start>(b, u_name + " began their journey into the Cataclysm.", ch);

    check_memorial<event_type::installs_cbm>(b, "Installed bionic: Alarm System.", ch, cbm);

    check_memorial<
        event_type::installs_faulty_cbm>(b, "Installed bad bionic: Alarm System.", ch, cbm);

    check_memorial<
        event_type::learns_martial_art>(b, "Learned Aikido.", ch, matype_id("style_aikido"));

    check_memorial<event_type::loses_addiction>(
        b, "Overcame addiction to alcohol.", ch, addiction_type_id("alcohol"));

    check_memorial<event_type::npc_becomes_hostile>(b, "npc_name became hostile.", ch2, "npc_name");

    check_memorial<event_type::opens_portal>(b, "Opened a portal.");

    check_memorial<event_type::opens_temple>(b, "Opened a strange temple.");

    check_memorial<event_type::player_levels_spell>(
        b, "Gained a spell level on Pew, Pew.", spell_id("test_spell_pew"), 5);

    check_memorial<event_type::releases_subspace_specimens>(b, "Released subspace specimens.");

    check_memorial<event_type::removes_cbm>(b, "Removed bionic: Alarm System.", ch, cbm);

    check_memorial<event_type::seals_hazardous_material_sarcophagus>(
        b, "Sealed a Hazardous Material Sarcophagus.");

    check_memorial<event_type::telefrags_creature>(
        b, "Telefragged a telefragged_name.", ch, "telefragged_name");

    check_memorial<event_type::teleglow_teleports>(b, "Spontaneous teleport.", ch);

    check_memorial<event_type::teleports_into_wall>(
        b, "Teleported into a obstacle_name.", ch, "obstacle_name");

    check_memorial<event_type::terminates_subspace_specimens>(b, "Terminated subspace specimens.");

    check_memorial<event_type::throws_up>(b, "Threw up.", ch);

    check_memorial<event_type::triggers_alarm>(b, "Set off an alarm.", ch);
}
