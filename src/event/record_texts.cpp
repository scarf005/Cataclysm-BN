#include "event/record_texts.h"

#include "addiction.h"
#include "bionics.h"
#include "calendar.h"
#include "color.h"
#include "game/bodypart.h"
#include "game/mission.h"
#include "itype.h"
#include "magic/magic.h"
#include "martialarts.h"
#include "monstergenerator.h"
#include "mtype.h"
#include "mutation.h"
#include "output.h"
#include "skill.h"
#include "translations.h"
#include "type_id.h"
#include "utils/enum_conversions.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <functional>
#include <nlohmann/json.hpp>
#include <string_view>
#include <utility>
#include <vector>

namespace records {
using nlohmann::json;

namespace {

/// A line of the memorial log for a man and for a woman.
struct memorial_line {
    std::string_view id;
    const char* male;
    const char* female;
};

/// The arguments are names or numbers; exp-server gives them as text in this order.
constexpr auto memorial_lines = std::to_array<memorial_line>({
    {"activates_artifact", translate_marker_context("memorial_male", "Activated the %s."),
     translate_marker_context("memorial_female", "Activated the %s.")},
    {"activates_mininuke", translate_marker_context("memorial_male", "Activated a mininuke."),
     translate_marker_context("memorial_female", "Activated a mininuke.")},
    {"consumed_mutagen", translate_marker_context("memorial_male", "Consumed mutagen."),
     translate_marker_context("memorial_female", "Consumed mutagen.")},
    {"injected_mutagen", translate_marker_context("memorial_male", "Injected mutagen."),
     translate_marker_context("memorial_female", "Injected mutagen.")},
    {"consumed_purifier", translate_marker_context("memorial_male", "Consumed purifier."),
     translate_marker_context("memorial_female", "Consumed purifier.")},
    {"injected_purifier", translate_marker_context("memorial_male", "Injected purifier."),
     translate_marker_context("memorial_female", "Injected purifier.")},
    {"injected_smart_purifier",
     translate_marker_context("memorial_male", "Injected smart purifier."),
     translate_marker_context("memorial_female", "Injected smart purifier.")},
    {"angers_amigara_horrors",
     translate_marker_context("memorial_male", "Angered a group of amigara horrors!"),
     translate_marker_context("memorial_female", "Angered a group of amigara horrors!")},
    {"awakes_dark_wyrms", translate_marker_context("memorial_male", "Awoke a group of dark wyrms!"),
     translate_marker_context("memorial_female", "Awoke a group of dark wyrms!")},
    {"becomes_wanted", translate_marker_context("memorial_male", "Became wanted by the police!"),
     translate_marker_context("memorial_female", "Became wanted by the police!")},
    {"broken_bone_mends", translate_marker_context("memorial_male", "Broken %s began to mend."),
     translate_marker_context("memorial_female", "Broken %s began to mend.")},
    {"buries_unknown",
     translate_marker_context("memorial_male", "You buried an unknown victim of the Cataclysm."),
     translate_marker_context("memorial_female", "You buried an unknown victim of The Cataclysm.")},
    {"buries_corpse", translate_marker_context("memorial_male", "You buried %s."),
     translate_marker_context("memorial_female", "You buried %s.")},
    {"causes_resonance_cascade",
     translate_marker_context("memorial_male", "Caused a resonance cascade."),
     translate_marker_context("memorial_female", "Caused a resonance cascade.")},
    {"kills_ape",
     translate_marker_context(
         "memorial_male", "Caught and killed an ape.  Prey doesn't have a name."),
     translate_marker_context(
         "memorial_female", "Caught and killed an ape.  Prey doesn't have a name.")},
    {"kills_delicious",
     translate_marker_context(
         "memorial_male", "Killed a delicious-looking innocent, %s, in cold blood."),
     translate_marker_context(
         "memorial_female", "Killed a delicious-looking innocent, %s, in cold blood.")},
    {"kills_weak",
     translate_marker_context(
         "memorial_male", "Killed an innocent, %s, in cold blood.  They were weak."),
     translate_marker_context(
         "memorial_female", "Killed an innocent, %s, in cold blood.  They were weak.")},
    {"kills_innocent", translate_marker_context("memorial_male", "Killed an innocent, %s."),
     translate_marker_context("memorial_female", "Killed an innocent, %s.")},
    {"kills_regretted",
     translate_marker_context(
         "memorial_male",
         "Killed an innocent person, %s, in cold blood and felt terrible afterwards."),
     translate_marker_context(
         "memorial_female",
         "Killed an innocent person, %s, in cold blood and felt terrible afterwards.")},
    {"kills_monster", translate_marker_context("memorial_male", "Killed a %s."),
     translate_marker_context("memorial_female", "Killed a %s.")},
    {"tr_bubblewrap", translate_marker_context("memorial_male", "Stepped on bubble wrap."),
     translate_marker_context("memorial_female", "Stepped on bubble wrap.")},
    {"tr_glass", translate_marker_context("memorial_male", "Stepped on glass."),
     translate_marker_context("memorial_female", "Stepped on glass.")},
    {"tr_beartrap", translate_marker_context("memorial_male", "Caught by a beartrap."),
     translate_marker_context("memorial_female", "Caught by a beartrap.")},
    {"tr_nailboard", translate_marker_context("memorial_male", "Stepped on a spiked board."),
     translate_marker_context("memorial_female", "Stepped on a spiked board.")},
    {"tr_caltrops", translate_marker_context("memorial_male", "Stepped on a caltrop."),
     translate_marker_context("memorial_female", "Stepped on a caltrop.")},
    {"tr_caltrops_glass", translate_marker_context("memorial_male", "Stepped on a glass caltrop."),
     translate_marker_context("memorial_female", "Stepped on a glass caltrop.")},
    {"tr_tripwire", translate_marker_context("memorial_male", "Tripped on a tripwire."),
     translate_marker_context("memorial_female", "Tripped on a tripwire.")},
    {"tr_crossbow", translate_marker_context("memorial_male", "Triggered a crossbow trap."),
     translate_marker_context("memorial_female", "Triggered a crossbow trap.")},
    {"tr_shotgun_1", translate_marker_context("memorial_male", "Triggered a shotgun trap."),
     translate_marker_context("memorial_female", "Triggered a shotgun trap.")},
    {"tr_blade", translate_marker_context("memorial_male", "Triggered a blade trap."),
     translate_marker_context("memorial_female", "Triggered a blade trap.")},
    {"tr_light_snare", translate_marker_context("memorial_male", "Triggered a light snare."),
     translate_marker_context("memorial_female", "Triggered a light snare.")},
    {"tr_heavy_snare", translate_marker_context("memorial_male", "Triggered a heavy snare."),
     translate_marker_context("memorial_female", "Triggered a heavy snare.")},
    {"tr_landmine", translate_marker_context("memorial_male", "Stepped on a land mine."),
     translate_marker_context("memorial_female", "Stepped on a land mine.")},
    {"tr_boobytrap", translate_marker_context("memorial_male", "Triggered a booby trap."),
     translate_marker_context("memorial_female", "Triggered a booby trap.")},
    {"tr_telepad", translate_marker_context("memorial_male", "Triggered a teleport trap."),
     translate_marker_context("memorial_female", "Triggered a teleport trap.")},
    {"tr_goo", translate_marker_context("memorial_male", "Stepped into thick goo."),
     translate_marker_context("memorial_female", "Stepped into thick goo.")},
    {"tr_dissector", translate_marker_context("memorial_male", "Stepped into a dissector."),
     translate_marker_context("memorial_female", "Stepped into a dissector.")},
    {"tr_pit", translate_marker_context("memorial_male", "Fell in a pit."),
     translate_marker_context("memorial_female", "Fell in a pit.")},
    {"tr_spike_pit", translate_marker_context("memorial_male", "Fell into a spiked pit."),
     translate_marker_context("memorial_female", "Fell into a spiked pit.")},
    {"tr_glass_pit",
     translate_marker_context("memorial_male", "Fell into a pit filled with glass shards."),
     translate_marker_context("memorial_female", "Fell into a pit filled with glass shards.")},
    {"tr_lava", translate_marker_context("memorial_male", "Stepped into lava."),
     translate_marker_context("memorial_female", "Stepped into lava.")},
    {"tr_sinkhole", translate_marker_context("memorial_male", "Stepped into a sinkhole."),
     translate_marker_context("memorial_female", "Stepped into a sinkhole.")},
    {"tr_ledge", translate_marker_context("memorial_male", "Fell down a ledge."),
     translate_marker_context("memorial_female", "Fell down a ledge.")},
    {"tr_temple_flood", translate_marker_context("memorial_male", "Triggered a flood trap."),
     translate_marker_context("memorial_female", "Triggered a flood trap.")},
    {"tr_shadow", translate_marker_context("memorial_male", "Triggered a shadow trap."),
     translate_marker_context("memorial_female", "Triggered a shadow trap.")},
    {"tr_drain", translate_marker_context("memorial_male", "Triggered a life-draining trap."),
     translate_marker_context("memorial_female", "Triggered a life-draining trap.")},
    {"tr_snake", translate_marker_context("memorial_male", "Triggered a shadow snake trap."),
     translate_marker_context("memorial_female", "Triggered a shadow snake trap.")},
    {"consumes_marloss_item", translate_marker_context("memorial_male", "Consumed a %s."),
     translate_marker_context("memorial_female", "Consumed a %s.")},
    {"crosses_marloss_threshold",
     translate_marker_context("memorial_male", "Opened the Marloss Gateway."),
     translate_marker_context("memorial_female", "Opened the Marloss Gateway.")},
    {"crosses_mycus_threshold",
     translate_marker_context("memorial_male", "Became one with the Mycus."),
     translate_marker_context("memorial_female", "Became one with the Mycus.")},
    {"dermatik_eggs_hatch", translate_marker_context("memorial_male", "Dermatik eggs hatched."),
     translate_marker_context("memorial_female", "Dermatik eggs hatched.")},
    {"dermatik_eggs_injected",
     translate_marker_context("memorial_male", "Injected with dermatik eggs."),
     translate_marker_context("memorial_female", "Injected with dermatik eggs.")},
    {"destroys_triffid_grove",
     translate_marker_context("memorial_male", "Destroyed a triffid grove."),
     translate_marker_context("memorial_female", "Destroyed a triffid grove.")},
    {"dies_from_asthma_attack",
     translate_marker_context("memorial_male", "Succumbed to an asthma attack."),
     translate_marker_context("memorial_female", "Succumbed to an asthma attack.")},
    {"overdose_datura", translate_marker_context("memorial_male", "Died of datura overdose."),
     translate_marker_context("memorial_female", "Died of datura overdose.")},
    {"overdose_jetinjector",
     translate_marker_context("memorial_male", "Died of a healing stimulant overdose."),
     translate_marker_context("memorial_female", "Died of a healing stimulant overdose.")},
    {"overdose_drunk", translate_marker_context("memorial_male", "Died of an alcohol overdose."),
     translate_marker_context("memorial_female", "Died of an alcohol overdose.")},
    {"overdose", translate_marker_context("memorial_male", "Died of a drug overdose."),
     translate_marker_context("memorial_female", "Died of a drug overdose.")},
    {"dies_of_infection", translate_marker_context("memorial_male", "Succumbed to the infection."),
     translate_marker_context("memorial_female", "Succumbed to the infection.")},
    {"dies_of_starvation", translate_marker_context("memorial_male", "Died of starvation."),
     translate_marker_context("memorial_female", "Died of starvation.")},
    {"dies_of_thirst", translate_marker_context("memorial_male", "Died of thirst."),
     translate_marker_context("memorial_female", "Died of thirst.")},
    {"digs_into_lava", translate_marker_context("memorial_male", "Dug a shaft into lava."),
     translate_marker_context("memorial_female", "Dug a shaft into lava.")},
    {"disarms_nuke", translate_marker_context("memorial_male", "Disarmed a nuclear missile."),
     translate_marker_context("memorial_female", "Disarmed a nuclear missile.")},
    {"eats_sewage", translate_marker_context("memorial_male", "Ate a sewage sample."),
     translate_marker_context("memorial_female", "Ate a sewage sample.")},
    {"evolves_mutation",
     translate_marker_context("memorial_male", "'%s' mutation turned into '%s'"),
     translate_marker_context("memorial_female", "'%s' mutation turned into '%s'")},
    {"exhumes_grave", translate_marker_context("memorial_male", "Exhumed a grave."),
     translate_marker_context("memorial_female", "Exhumed a grave.")},
    {"fails_to_install_cbm",
     translate_marker_context("memorial_male", "Failed install of bionic: %s."),
     translate_marker_context("memorial_female", "Failed install of bionic: %s.")},
    {"fails_to_remove_cbm",
     translate_marker_context("memorial_male", "Failed to remove bionic: %s."),
     translate_marker_context("memorial_female", "Failed to remove bionic: %s.")},
    {"falls_asleep_from_exhaustion",
     translate_marker_context("memorial_male", "Succumbed to lack of sleep."),
     translate_marker_context("memorial_female", "Succumbed to lack of sleep.")},
    {"fuel_tank_explodes",
     translate_marker_context("memorial_male", "The fuel tank of the %s exploded!"),
     translate_marker_context("memorial_female", "The fuel tank of the %s exploded!")},
    {"gains_addiction", translate_marker_context("memorial_male", "Became addicted to %s."),
     translate_marker_context("memorial_female", "Became addicted to %s.")},
    {"gains_mutation", translate_marker_context("memorial_male", "Gained the mutation '%s'."),
     translate_marker_context("memorial_female", "Gained the mutation '%s'.")},
    {"gains_skill_level",
     translate_marker_context("memorial_male", "Reached skill level %1$d in %2$s."),
     translate_marker_context("memorial_female", "Reached skill level %1$d in %2$s.")},
    {"ends_life", translate_marker_context("memorial_male", "%s committed suicide."),
     translate_marker_context("memorial_female", "%s committed suicide.")},
    {"is_killed", translate_marker_context("memorial_male", "%s was killed."),
     translate_marker_context("memorial_female", "%s was killed.")},
    {"last_words", translate_marker_context("memorial_male", "Last words: %s"),
     translate_marker_context("memorial_female", "Last words: %s")},
    {"game_start",
     translate_marker_context("memorial_male", "%s began their journey into the Cataclysm."),
     translate_marker_context("memorial_female", "%s began their journey into the Cataclysm.")},
    {"installs_cbm", translate_marker_context("memorial_male", "Installed bionic: %s."),
     translate_marker_context("memorial_female", "Installed bionic: %s.")},
    {"installs_faulty_cbm", translate_marker_context("memorial_male", "Installed bad bionic: %s."),
     translate_marker_context("memorial_female", "Installed bad bionic: %s.")},
    {"learns_martial_art", translate_marker_context("memorial_male", "Learned %s."),
     translate_marker_context("memorial_female", "Learned %s.")},
    {"loses_addiction", translate_marker_context("memorial_male", "Overcame addiction to %s."),
     translate_marker_context("memorial_female", "Overcame addiction to %s.")},
    {"npc_becomes_hostile", translate_marker_context("memorial_male", "%s became hostile."),
     translate_marker_context("memorial_female", "%s became hostile.")},
    {"opens_portal", translate_marker_context("memorial_male", "Opened a portal."),
     translate_marker_context("memorial_female", "Opened a portal.")},
    {"opens_temple", translate_marker_context("memorial_male", "Opened a strange temple."),
     translate_marker_context("memorial_female", "Opened a strange temple.")},
    {"player_levels_spell",
     translate_marker_context("memorial_male", "Gained a spell level on %s."),
     translate_marker_context("memorial_female", "Gained a spell level on %s.")},
    {"releases_subspace_specimens",
     translate_marker_context("memorial_male", "Released subspace specimens."),
     translate_marker_context("memorial_female", "Released subspace specimens.")},
    {"removes_cbm", translate_marker_context("memorial_male", "Removed bionic: %s."),
     translate_marker_context("memorial_female", "Removed bionic: %s.")},
    {"seals_hazardous_material_sarcophagus",
     translate_marker_context("memorial_male", "Sealed a Hazardous Material Sarcophagus."),
     translate_marker_context("memorial_female", "Sealed a Hazardous Material Sarcophagus.")},
    {"telefrags_creature", translate_marker_context("memorial_male", "Telefragged a %s."),
     translate_marker_context("memorial_female", "Telefragged a %s.")},
    {"teleglow_teleports", translate_marker_context("memorial_male", "Spontaneous teleport."),
     translate_marker_context("memorial_female", "Spontaneous teleport.")},
    {"teleports_into_wall", translate_marker_context("memorial_male", "Teleported into a %s."),
     translate_marker_context("memorial_female", "Teleported into a %s.")},
    {"terminates_subspace_specimens",
     translate_marker_context("memorial_male", "Terminated subspace specimens."),
     translate_marker_context("memorial_female", "Terminated subspace specimens.")},
    {"throws_up", translate_marker_context("memorial_male", "Threw up."),
     translate_marker_context("memorial_female", "Threw up.")},
    {"triggers_alarm", translate_marker_context("memorial_male", "Set off an alarm."),
     translate_marker_context("memorial_female", "Set off an alarm.")},
    {"dark_wyrms_come",
     translate_marker_context("memorial_male", "Drew the attention of more dark wyrms!"),
     translate_marker_context("memorial_female", "Drew the attention of more dark wyrms!")},
    {"water_at_knees", translate_marker_context("memorial_male", "Water level reached knees."),
     translate_marker_context("memorial_female", "Water level reached knees.")},
    {"water_at_ceiling",
     translate_marker_context("memorial_male", "Water level reached the ceiling."),
     translate_marker_context("memorial_female", "Water level reached the ceiling.")},
    {"invader_destroyed", translate_marker_context("memorial_male", "Destroyed a harmful invader."),
     translate_marker_context("memorial_female", "Destroyed a harmful invader.")},
    {"fungus_burned_out",
     translate_marker_context(
         "memorial_male", "Burned out a particularly nasty fungal infestation."),
     translate_marker_context(
         "memorial_female", "Burned out a particularly nasty fungal infestation.")},
    {"toxic_reaction",
     translate_marker_context("memorial_male", "Suffered a toxic marloss/mutagen reaction."),
     translate_marker_context("memorial_female", "Suffered a toxic marloss/mutagen reaction.")},
    {"shown_gateway",
     translate_marker_context("memorial_male", "Was shown to the Marloss Gateway."),
     translate_marker_context("memorial_female", "Was shown to the Marloss Gateway.")},
    {"marloss_rejection", translate_marker_context("memorial_male", "Suffered Marloss Rejection."),
     translate_marker_context("memorial_female", "Suffered Marloss Rejection.")},
    {"portal_closed_in",
     translate_marker_context("memorial_male", "Closed the portal in %1$.1f days (%2$d seconds)."),
     translate_marker_context(
         "memorial_female", "Closed the portal in %1$.1f days (%2$d seconds).")},
    {"portal_sacrifice",
     translate_marker_context("memorial_male", "Sacrificed their life to close the portal."),
     translate_marker_context("memorial_female", "Sacrificed their life to close the portal.")},
    {"portal_survived", translate_marker_context("memorial_male", "Safely closed the portal."),
     translate_marker_context("memorial_female", "Safely closed the portal.")},
    {"fell_off_mount", translate_marker_context("memorial_male", "Fell off a mount."),
     translate_marker_context("memorial_female", "Fell off a mount.")},
    {"armor_destroyed",
     translate_marker_context("memorial_male", "Worn %s was completely destroyed."),
     translate_marker_context("memorial_female", "Worn %s was completely destroyed.")},
    {"hibernates", translate_marker_context("memorial_male", "Entered hibernation."),
     translate_marker_context("memorial_female", "Entered hibernation.")},
    {"power_capacity_lost",
     translate_marker_context("memorial_male", "Lost %d units of power capacity."),
     translate_marker_context("memorial_female", "Lost %d units of power capacity.")},
});

struct sentence {
    std::string_view id;
    const char* text;
};

constexpr auto sentences = std::to_array<sentence>({
    {"since_cataclysm", translate_marker("time of cataclysm")},
    {"since_start", translate_marker("start of game")},
    {"at_least_left", translate_marker("At least %s from %s (%s remaining)")},
    {"within_left", translate_marker("Within %s of %s (%s remaining)")},
    {"at_least_passed", translate_marker("At least %s from %s (passed)")},
    {"within_passed", translate_marker("Within %s of %s (passed)")},
    {"skill_at_least", translate_marker("Attain skill level of %i in %s (%i/%i)")},
    {"skill_at_most", translate_marker("Stay at or below skill level of %i in %s (%i/%i)")},
    {"kill_at_least", translate_marker("Kill at least %i %s%s")},
    {"kill_none", translate_marker("Don't kill even a single %s")},
    {"kill_at_most", translate_marker("Kill no more than %i %s%s")},
    {"kill_any", translate_marker("Kill any number of %s")},
    {"failed_mark", translate_marker(" (failed)")},
    {"triggered_by", translate_marker("Triggered by ")},
    {"part_of", translate_marker("%s/%s ")},
    {"completed_on", translate_marker("Completed %s")},
    {"lacks_watcher", translate_marker("\nInternal error: achievement lacks watcher.")},
    {"no_achievements", translate_marker("This game has no valid achievements.\n")},
    {"achievements_note",
     translate_marker(
         "Note that only achievements that existed when you started this game and still exist now will appear here.")},
    {"no_scores", translate_marker("This game has no valid scores.\n")},
    {"scores_note",
     translate_marker(
         "\nNote that only scores that existed when you started this game and still exist now will appear here.")},
    {"score", translate_marker("%2$s %1$s")},
    {"scores", translate_marker("Scores")},
    {"show", translate_marker("Show")},
    {"tab_achievements", translate_marker("ACHIEVEMENTS")},
    {"tab_scores", translate_marker("SCORES")},
    {"tab_kills", translate_marker("KILLS")},
    {"diary_of", translate_marker("%s's Diary")},
    {"open_page", translate_marker("Open page")},
    {"delete_page", translate_marker("Delete this page from the diary?")},
    {"export_diary", translate_marker("Export the diary as .md?")},
    {"save_entry", translate_marker("Save entry?")},
    {"entry", translate_marker("Entry: %1$d/%2$d")},
    {"since_last_entry", translate_marker("%1$s%2$s since last entry")},
    {"location", translate_marker("Location: %1$s")},
    {"diary_stats", translate_marker("Stats:")},
    {"strength", translate_marker("Strength: %d")},
    {"dexterity", translate_marker("Dexterity: %d")},
    {"intelligence", translate_marker("Intelligence: %d")},
    {"perception", translate_marker("Perception: %d")},
    {"strength_changed", translate_marker("Strength: %d -> %d")},
    {"dexterity_changed", translate_marker("Dexterity: %d -> %d")},
    {"intelligence_changed", translate_marker("Intelligence: %d -> %d")},
    {"perception_changed", translate_marker("Perception: %d -> %d")},
    {"level", translate_marker("%s: %d")},
    {"level_changed", translate_marker("%s: %d -> %d")},
    {"diary_skills", translate_marker("Skills:")},
    {"mutations", translate_marker("Mutations:")},
    {"gained_mutations", translate_marker("Gained mutations:")},
    {"lost_mutations", translate_marker("Lost mutations:")},
    {"bionics", translate_marker("Bionics:")},
    {"new_bionics", translate_marker("New bionics:")},
    {"lost_bionics", translate_marker("Lost bionics:")},
    {"max_power", translate_marker("Max power:")},
    {"known_spells", translate_marker("Known spells:")},
    {"new_spells", translate_marker("Improved/new spells: ")},
    {"known_styles", translate_marker("Known martial arts:")},
    {"new_styles", translate_marker("New martial arts:")},
    {"active_missions", translate_marker("Active missions:")},
    {"completed_missions", translate_marker("Completed missions:")},
    {"failed_missions", translate_marker("Failed missions:")},
    {"new_missions", translate_marker("New missions:")},
    {"new_completed", translate_marker("New completed missions:")},
    {"new_failed", translate_marker("New failed missions:")},
    {"diary_kills", translate_marker("Kills:")},
    {"npc_kills", translate_marker("NPC killed:")},
    {"unemployed_male", translate_marker("an unemployed male")},
    {"unemployed_female", translate_marker("an unemployed female")},
    {"a_profession", translate_marker("a %s")},
    {"memorial_file", translate_marker("Cataclysm: Bright Nights version %s memorial file")},
    {"in_memory_of", translate_marker("In memory of: %s")},
    {"was_when", translate_marker("%1$s was %2$s when the apocalypse began.")},
    {"died_on", translate_marker("%1$s died on %2$s.")},
    {"killed_in", translate_marker("%1$s was killed in a %2$s.")},
    {"cash", translate_marker("Cash on hand: %s")},
    {"final_hp", translate_marker("Final HP:")},
    {"hp_head", translate_marker(" Head: %d/%d")},
    {"hp_torso", translate_marker("Torso: %d/%d")},
    {"hp_arm_l", translate_marker("L Arm: %d/%d")},
    {"hp_arm_r", translate_marker("R Arm: %d/%d")},
    {"hp_leg_l", translate_marker("L Leg: %d/%d")},
    {"hp_leg_r", translate_marker("R Leg: %d/%d")},
    {"final_stats", translate_marker("Final Stats:")},
    {"base_stats", translate_marker("Base Stats:")},
    {"stat_str", translate_marker("Str %d")},
    {"stat_dex", translate_marker("Dex %d")},
    {"stat_int", translate_marker("Int %d")},
    {"stat_per", translate_marker("Per %d")},
    {"final_messages", translate_marker("Final Messages:")},
    {"kills", translate_marker("Kills:")},
    {"no_kills", translate_marker("No monsters were killed.")},
    {"total_kills", translate_marker("Total kills: %d")},
    {"skills", translate_marker("Skills:")},
    {"skill_line", translate_marker("%s: %d (%d %%)")},
    {"traits", translate_marker("Traits:")},
    {"none", translate_marker("(None)")},
    {"effects", translate_marker("Ongoing Effects:")},
    {"pain", translate_marker("Pain")},
    {"no_bionics", translate_marker("No bionics were installed.")},
    {"bionic_power", translate_marker("Bionic Power: %d/%d")},
    {"weapon", translate_marker("Weapon:")},
    {"equipment", translate_marker("Equipment:")},
    {"inventory", translate_marker("Inventory:")},
    {"lifetime", translate_marker("Lifetime Stats and Scores")},
    {"history", translate_marker("Game History")},
});

/// The sentence with its placeholders, for `n` things.
auto sentence_of(const std::string& id, const bool is_male, const int n) -> std::string {
    if (id == "monsters") {
        return vpgettext("achievement kill requirement", "monster", "monsters", n);
    }
    if (id == "days") { return vgettext("%d day, ", "%d days, ", n); }
    //~ The "%s" will be replaced by an epitaph as displayed in the memorial files. Replace the
    // quotation marks as appropriate for your language.
    if (id == "epitaph") { return pgettext("epitaph", "\"%s\""); }
    if (const auto found = std::ranges::find(sentences, id, &sentence::id);
        found != sentences.end()) {
        return _(found->text);
    }
    if (const auto found = std::ranges::find(memorial_lines, id, &memorial_line::id);
        found != memorial_lines.end()) {
        return is_male ? pgettext("memorial_male", found->male)
                       : pgettext("memorial_female", found->female);
    }
    return id;
}

/// Put `args`, which are text already, in the places that printf would fill.
auto filled(const std::string_view format, const std::vector<std::string>& args) -> std::string {
    constexpr auto digits = std::string_view{"0123456789"};
    auto result = std::string{};
    auto next = std::size_t{0};
    for (auto at = std::size_t{0}; at < format.size(); ++at) {
        if (format[at] != '%') {
            result += format[at];
            continue;
        }
        if (++at < format.size() && format[at] == '%') {
            result += '%';
            continue;
        }
        const auto after = format.find_first_not_of(digits, at);
        if (after != std::string_view::npos && after > at && format[after] == '$') {
            next = std::stoul(std::string(format.substr(at, after - at))) - 1;
            at = after + 1;
        }
        at = std::min(format.find_first_of("disf", at), format.size());
        if (next < args.size()) { result += args[next]; }
        ++next;
    }
    return result;
}

/// What a value of an event is called; its id if the data no longer has it.
auto name_of(const std::string& type, const std::string& id, const int n) -> std::string {
    const auto named = [&]<typename Id>(const Id& known, const auto& name) {
        return known.is_valid() ? std::invoke(name, *known) : id;
    };
    if (type == "mtype_id") {
        return named(mtype_id(id), [&](const mtype& it) { return it.nname(n); });
    }
    if (type == "species_id") {
        return named(species_id(id), [&](const species_type& it) { return it.name.translated(n); });
    }
    if (type == "itype_id") {
        return named(itype_id(id), [&](const itype& it) { return it.nname(n); });
    }
    if (type == "trait_id") { return named(trait_id(id), &mutation_branch::name); }
    if (type == "skill_id") { return named(skill_id(id), &Skill::name); }
    const auto translated = [](const auto& it) { return it.name.translated(); };
    if (type == "bionic_id") { return named(bionic_id(id), translated); }
    if (type == "matype_id") { return named(matype_id(id), translated); }
    if (type == "spell_id") { return named(spell_id(id), translated); }
    if (type == "addiction_type_id") {
        const auto addiction = addiction_type_id(id);
        return addiction.is_valid() ? addiction_type_name(addiction) : id;
    }
    if (type == "body_part") {
        return io::enum_is_valid<body_part>(id)
                 ? body_part_name(io::string_to_enum<body_part>(id))
                 : id;
    }
    if (type == "mission") {
        auto* const found = mission::find(std::stoi(id));
        return found ? found->name() : id;
    }
    return id;
}

auto date_of(const json& text) -> std::string {
    const auto date = to_string(time_point::from_turn(text.at("date").get<int>()));
    const auto part = text.value("part", std::string{});
    const auto comma = date.find_last_of(',');
    if (part.empty() || comma == std::string::npos) { return part == "time" ? "" : date; }
    if (part == "season") { return date.substr(0, comma + 1); }
    auto time = date.substr(std::min(comma + 2, date.size()));
    if (!time.empty()) { time[0] = std::toupper(static_cast<unsigned char>(time[0])); }
    return time;
}

} // namespace

auto text_of(const json& text) -> std::string {
    if (text.is_string()) { return text.get<std::string>(); }
    const auto n = text.value("n", 1);
    const auto pair = [&](const char* key) {
        return text.at(key).get<std::pair<std::string, std::string>>();
    };
    if (text.contains("join")) {
        auto result = std::string{};
        for (const auto& part : text.at("join")) { result += text_of(part); }
        return result;
    }
    if (text.contains("say")) {
        auto args = std::vector<std::string>{};
        for (const auto& arg : text.value("args", json::array())) { args.push_back(text_of(arg)); }
        return filled(sentence_of(text.at("say"), text.value("male", true), n), args);
    }
    if (text.contains("msg")) {
        const auto msg = text.at("msg").get<std::string>();
        if (msg.empty()) { return msg; }
        const auto context = text.value("ctxt", std::string{});
        if (!text.contains("plural")) {
            return context.empty() ? _(msg) : pgettext(context.c_str(), msg.c_str());
        }
        const auto plural = text.at("plural").get<std::string>();
        return context.empty()
                 ? vgettext(msg.c_str(), plural.c_str(), n)
                 : vpgettext(context.c_str(), msg.c_str(), plural.c_str(), n);
    }
    if (text.contains("name")) {
        const auto [type, id] = pair("name");
        return name_of(type, id, n);
    }
    if (text.contains("colored")) {
        const auto [type, id] = pair("colored");
        const auto trait = trait_id(id);
        return trait.is_valid() ? colorize(trait->name(), trait->get_display_color()) : id;
    }
    if (text.contains("symbol")) {
        const auto monster = mtype_id(pair("symbol").second);
        return monster.is_valid() ? colorize(monster->sym, monster->color) : "?";
    }
    if (text.contains("date")) { return date_of(text); }
    if (text.contains("duration")) {
        return to_string(time_duration::from_turns(text.at("duration").get<int>()));
    }
    if (text.contains("sorted")) {
        auto entries = std::vector<std::pair<std::string, std::string>>{};
        for (const auto& entry : text.at("sorted")) {
            entries.emplace_back(text_of(entry.at(0)), text_of(entry.at(1)));
        }
        std::ranges::
            stable_sort(entries, localized_compare, &std::pair<std::string, std::string>::first);
        auto result = std::string{};
        for (const auto& [key, entry] : entries) { result += entry; }
        return result;
    }
    const auto plain = remove_color_tags(text_of(text.at("folded")));
    const auto width = text.at("width").get<int>();
    if (width == 0) { return plain; }
    auto result = std::string{};
    for (const auto& line : foldstring(plain, width)) { result += line + "\n"; }
    return result;
}

auto put_words(json& value) -> void {
    if (value.is_object() && value.size() == 1 && value.contains("text")) {
        value = text_of(value.at("text"));
    } else if (value.is_structured()) {
        for (auto& part : value) { put_words(part); }
    }
}

} // namespace records
