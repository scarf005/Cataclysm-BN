#include "../overmap/overmapbuffer.h"
#include "action_time_scale.h"
#include "calendar.h"
#include "cata_utility.h"
#include "creature.h"
#include "debug.h"
#include "effect.h"
#include "emit.h"
#include "enums.h"
#include "field.h"
#include "field_ignition_utils.h"
#include "field_type.h"
#include "fire.h"
#include "fungal_effects.h"
#include "game/bodypart.h"
#include "game/damage.h"
#include "game/map_constants.h"
#include "int_id.h"
#include "item.h"
#include "item/material.h"
#include "itype.h"
#include "make_static.h"
#include "map.h"
#include "map/scent_block.h"
#include "map/submap_load_manager.h"
#include "map_iterator.h"
#include "mapbuffer.h"
#include "mapdata.h"
#include "math/line.h"
#include "math/point.h"
#include "messages.h"
#include "monster.h"
#include "mtype.h"
#include "npc.h"
#include "player.h"
#include "pldata.h"
#include "profile.h"
#include "rng.h"
#include "submap.h"
#include "submap_fields.h"
#include "teleport.h"
#include "translations.h"
#include "type_id.h"
#include "units.h"
#include "utils/string_id.h"
#include "vehicle/veh_type.h"
#include "vehicle/vehicle.h"
#include "vehicle/vpart_position.h"
#include "weather/weather.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <cstddef>
#include <list>
#include <memory>
#include <optional>
#include <queue>
#include <ranges>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

static const itype_id itype_rm13_armor_on("rm13_armor_on");

static const species_id FUNGUS("FUNGUS");
static const species_id INSECT("INSECT");
static const species_id SPIDER("SPIDER");

static const bionic_id bio_heatsink("bio_heatsink");

static const efftype_id effect_badpoison("badpoison");
static const efftype_id effect_blind("blind");
static const efftype_id effect_corroding("corroding");
static const efftype_id effect_fungus("fungus");
static const efftype_id effect_onfire("onfire");
static const efftype_id effect_poison("poison");
static const efftype_id effect_stung("stung");
static const efftype_id effect_stunned("stunned");
static const efftype_id effect_teargas("teargas");
static const efftype_id effect_webbed("webbed");

static const trait_id trait_ACIDPROOF("ACIDPROOF");
static const trait_id trait_ELECTRORECEPTORS("ELECTRORECEPTORS");
static const trait_id trait_M_IMMUNE("M_IMMUNE");
static const trait_id trait_M_SKIN2("M_SKIN2");
static const trait_id trait_M_SKIN3("M_SKIN3");
static const trait_id trait_THRESH_MARLOSS("THRESH_MARLOSS");
static const trait_id trait_THRESH_MYCUS("THRESH_MYCUS");
static const trait_id trait_WEB_WALKER("WEB_WALKER");


void create_burnproducts(
    std::vector<detached_ptr<item>>& out, const item& fuel, const units::mass& burned_mass) {
    auto all_mats = fuel.made_of();
    if (all_mats.empty()) { return; }
    const auto by_weight = burned_mass / all_mats.size();
    std::ranges::for_each(all_mats, [&](material_id& mat) {
        std::ranges::for_each(mat->burn_products(), [&](const auto& bp) {
            const auto id = bp.first;
            if (fuel.typeId() == id) { return; }
            const auto n = static_cast<int>(std::floor(bp.second * (by_weight / id->weight)));
            if (n <= 0) { return; }
            if (id->count_by_charges()) {
                out.push_back(item::spawn(id, calendar::turn, n));
                return;
            }
            for (auto i = 0; i < n; i++) { out.push_back(item::spawn(id)); }
        });
    });
}

// Use a helper for a bit less boilerplate
auto map::burn_body_part(player& u, field_entry& cur, body_part bp_token, const int scale) -> int {
    bodypart_str_id bp = convert_bp(bp_token);
    int total_damage = 0;
    const int intensity = cur.get_field_intensity();
    const int damage = rng(1, (scale + intensity) / 2);
    // A bit ugly, but better than being annoyed by acid when in hazmat
    if (u.get_armor_type(DT_ACID, bp) < damage) {
        const dealt_damage_instance ddi =
            u.deal_damage(nullptr, bp.id(), damage_instance(DT_ACID, damage));
        total_damage += ddi.total_damage();
    }
    // Represents acid seeping in rather than being splashed on
    u.add_env_effect(effect_corroding, bp, 2 + intensity,
                     time_duration::from_turns(rng(2, 1 + intensity)), bp, 0);
    return total_damage;
}


auto ter_furn_has_flag(const ter_t& ter, const furn_t& furn, const ter_bitflags flag) -> bool {
    return ter.has_flag(flag) || furn.has_flag(flag);
}

// This entire function makes very little sense. Why are the rules the way they are? Why does
// walking into some things destroy them but not others?

/*
Function: step_in_field
Triggers any active abilities a field effect would have. Fire burns you, acid melts you, etc.
If you add a field effect that interacts with the player place a case statement in the switch here.
What a field does over time (spreading, decay, burning) is in process_fields()
*/
void map::player_in_field(player& u) {
    // A copy of the current field for reference. Do not add fields to it, use map::add_field
    field& curfield = get_field(u.bub_pos());
    // Are we inside?
    bool inside = false;
    // If we are in a vehicle figure out if we are inside (reduces effects usually)
    // and what part of the vehicle we need to deal with.
    if (u.in_vehicle) {
        if (const optional_vpart_position vp = veh_at(u.bub_pos())) { inside = vp->is_inside(); }
    }

    // Iterate through all field effects on this tile.
    // Do not remove the field with remove_field, instead set it's intensity to 0. It will be
    // removed later by the field processing, which will also adjust field_count accordingly.
    for (auto& field_list_it : curfield) {
        field_entry& cur = field_list_it.second;
        if (!cur.is_field_alive()) { continue; }

        // Do things based on what field effect we are currently in.
        const field_type_id ft = cur.get_field_type();
        if (ft == fd_web) {
            // If we are in a web, can't walk in webs or are in a vehicle, get webbed maybe.
            // Moving through multiple webs stacks the effect.
            if (!u.has_trait(trait_WEB_WALKER) && !u.in_vehicle) {
                // Between 5 and 15 minus your current web level.
                u.add_effect(effect_webbed, 1_turns, bodypart_str_id::NULL_ID(),
                             cur.get_field_intensity());
                // It is spent.
                cur.set_field_intensity(0);
                continue;
                // A moving vehicle tears the web on its tile.
            } else if (u.in_moving_vehicle()) {
                cur.set_field_intensity(0);
                continue;
            }
        }
        if (ft == fd_acid) {
            // Assume vehicles block acid damage entirely,
            // you're certainly not standing in it.
            if (!u.in_vehicle && !u.has_trait(trait_ACIDPROOF)) {
                int total_damage = 0;
                total_damage += burn_body_part(u, cur, bp_foot_l, 2);
                total_damage += burn_body_part(u, cur, bp_foot_r, 2);
                const bool on_ground = u.is_on_ground();
                if (on_ground) {
                    // Apply the effect to the remaining body parts
                    total_damage += burn_body_part(u, cur, bp_leg_l, 2);
                    total_damage += burn_body_part(u, cur, bp_leg_r, 2);
                    total_damage += burn_body_part(u, cur, bp_hand_l, 2);
                    total_damage += burn_body_part(u, cur, bp_hand_r, 2);
                    total_damage += burn_body_part(u, cur, bp_torso, 2);
                    // Less arms = less ability to keep upright
                    if ((!u.has_two_arms() && one_in(4)) || one_in(2)) {
                        total_damage += burn_body_part(u, cur, bp_arm_l, 1);
                        total_damage += burn_body_part(u, cur, bp_arm_r, 1);
                        total_damage += burn_body_part(u, cur, bp_head, 1);
                    }
                }

                if (on_ground && total_damage > 0) {
                    u.add_msg_player_or_npc(
                        m_bad, _("The acid burns your body!"),
                        _("The acid burns <npcname>s body!"));
                } else if (total_damage > 0) {
                    u.add_msg_player_or_npc(
                        m_bad, _("The acid burns your legs and feet!"),
                        _("The acid burns <npcname>s legs and feet!"));
                } else if (on_ground) {
                    u.add_msg_if_player(m_warning, _("You're lying in a pool of acid"));
                } else {
                    u.add_msg_if_player(m_warning, _("You're standing in a pool of acid"));
                }

                u.check_dead_state();
            }
        }
        if (ft == fd_sap) {
            // Sap does nothing to cars.
            if (!u.in_vehicle) {
                // Use up sap.
                cur.set_field_intensity(cur.get_field_intensity() - 1);
            }
        }
        if (ft == fd_sludge) {
            // Sludge is on the ground, but you are above the ground when boarded on a vehicle
            if (!u.in_vehicle) {
                u.add_msg_if_player(
                    m_bad, _("The sludge is thick and sticky.  You struggle to pull free."));
                u.moves -= cur.get_field_intensity() * 300;
                cur.set_field_intensity(0);
            }
        }
        if (ft == fd_fire) {
            // Heatsink or suit prevents ALL fire damage.
            if (!u.has_active_bionic(bio_heatsink) && !u.is_wearing(itype_rm13_armor_on)) {

                // To modify power of a field based on... whatever is relevant for the effect.
                int adjusted_intensity = cur.get_field_intensity();
                // Burn the player. Less so if you are in a car or ON a car.
                if (u.in_vehicle) {
                    if (inside) {
                        adjusted_intensity -= 2;
                    } else {
                        adjusted_intensity -= 1;
                    }
                }

                if (adjusted_intensity >= 1) {
                    // Burn message by intensity
                    static const std::array<std::string, 4> player_burn_msg = {
                        {translate_marker("You burn your legs and feet!"),
                         translate_marker("You're burning up!"),
                         translate_marker("You're set ablaze!"),
                         translate_marker("Your whole body is burning!")}};
                    static const std::array<std::string, 4> npc_burn_msg = {
                        {translate_marker("<npcname> burns their legs and feet!"),
                         translate_marker("<npcname> is burning up!"),
                         translate_marker("<npcname> is set ablaze!"),
                         translate_marker("<npcname>s whole body is burning!")}};
                    static const std::array<std::string, 4> player_warn_msg = {
                        {translate_marker("You're standing in a fire!"),
                         translate_marker("You're waist-deep in a fire!"),
                         translate_marker("You're surrounded by raging fire!"),
                         translate_marker("You're lying in fire!")}};

                    const int burn_min = adjusted_intensity;
                    const int burn_max = 3 * adjusted_intensity + 3;
                    std::list<bodypart_id> parts_burned;
                    int msg_num = adjusted_intensity - 1;
                    if (!u.is_on_ground()) {
                        switch (adjusted_intensity) {
                            case 3:
                                parts_burned.emplace_back("hand_l");
                                parts_burned.emplace_back("hand_r");
                                parts_burned.emplace_back("arm_l");
                                parts_burned.emplace_back("arm_r");
                            /* fallthrough */
                            case 2:
                                parts_burned.emplace_back("torso");
                            /* fallthrough */
                            case 1:
                                parts_burned.emplace_back("foot_l");
                                parts_burned.emplace_back("foot_r");
                                parts_burned.emplace_back("leg_l");
                                parts_burned.emplace_back("leg_r");
                        }
                    } else {
                        // Lying in the fire is BAAAD news, hits every body part.
                        msg_num = 3;
                        const auto& all_bps = u.get_all_body_parts(true);
                        for (const auto& bp : all_bps) { parts_burned.emplace_back(bp); }
                    }

                    int total_damage = 0;
                    for (const bodypart_id part_burned : parts_burned) {
                        const dealt_damage_instance dealt = u.deal_damage(
                            nullptr, part_burned,
                            damage_instance(DT_HEAT, rng(burn_min, burn_max)));
                        total_damage += dealt.type_damage(DT_HEAT);
                    }
                    if (total_damage > 0) {
                        u.add_msg_player_or_npc(
                            m_bad, _(player_burn_msg[msg_num]), _(npc_burn_msg[msg_num]));
                    } else {
                        u.add_msg_if_player(m_warning, _(player_warn_msg[msg_num]));
                    }
                    u.check_dead_state();
                }
            }
        }
        if (ft == fd_tear_gas) {
            // Tear gas will both give you teargas disease and/or blind you.
            if ((cur.get_field_intensity() > 1 || !one_in(3)) && (!inside || one_in(3))) {
                u.add_env_effect(effect_teargas, body_part_eyes, 5, 20_seconds);
            }
            if (cur.get_field_intensity() > 1 && (!inside || one_in(3))) {
                u.add_env_effect(
                    effect_blind, body_part_eyes, cur.get_field_intensity() * 2, 10_seconds);
            }
        }
        if (ft == fd_fungal_haze) {
            if (!u.has_trait(trait_M_IMMUNE) && (!inside || one_in(4))) {
                u.add_env_effect(
                    effect_fungus, body_part_mouth, 4, 10_minutes, bodypart_str_id::NULL_ID());
                u.add_env_effect(
                    effect_fungus, body_part_eyes, 4, 10_minutes, bodypart_str_id::NULL_ID());
            }
        }
        if (ft == fd_dazzling) {
            if (cur.get_field_intensity() > 1 || one_in(5)) {
                u.add_env_effect(effect_blind, body_part_eyes, 10, 10_turns);
            } else {
                u.add_env_effect(effect_blind, body_part_eyes, 2, 2_turns);
            }
        }

        if (cur.extra_radiation_min() > 0) {
            // Get irradiated by the nuclear fallout.
            const float rads =
                rng(cur.extra_radiation_min() + 1,
                    cur.extra_radiation_max() * (cur.extra_radiation_max() + 1));
            const bool rad_proof = !u.irradiate(rads);
            // TODO: Reduce damage for rad resistant?
            if (cur.radiation_hurt_damage_min() > 0 && !rad_proof) {
                u.add_msg_if_player(m_bad, cur.radiation_hurt_message());
                u.hurtall(rng(cur.radiation_hurt_damage_min(), cur.radiation_hurt_damage_max()),
                          nullptr);
            }
        }
        if (ft == fd_flame_burst) {
            // A burst of flame? Only hits the legs and torso.
            if (!inside) {
                // Fireballs can't touch you inside a car.
                // Heatsink or suit stops fire.
                if (!u.has_active_bionic(bio_heatsink) && !u.is_wearing(itype_rm13_armor_on)) {
                    u.add_msg_player_or_npc(
                        m_bad, _("You're torched by flames!"),
                        _("<npcname> is torched by flames!"));
                    u.deal_damage(
                        nullptr, bodypart_id("leg_l"), damage_instance(DT_HEAT, rng(2, 6)));
                    u.deal_damage(
                        nullptr, bodypart_id("leg_r"), damage_instance(DT_HEAT, rng(2, 6)));
                    u.deal_damage(
                        nullptr, bodypart_id("torso"), damage_instance(DT_HEAT, rng(4, 9)));
                    u.check_dead_state();
                } else {
                    u.add_msg_player_or_npc(
                        _("These flames do not burn you."),
                        _("Those flames do not burn <npcname>."));
                }
            }
        }
        if (ft == fd_electricity) {
            // Small universal damage based on intensity, only if not electroproofed.
            if (!u.is_elec_immune()) {
                int total_damage = 0;

                for (const bodypart_id& bp : u.get_all_body_parts(true)) {
                    const int dmg = rng(1, cur.get_field_intensity());
                    total_damage +=
                        u.deal_damage(nullptr, bp, damage_instance(DT_ELECTRIC, dmg))
                            .total_damage();
                }

                if (total_damage > 0) {
                    if (u.has_trait(trait_ELECTRORECEPTORS)) {
                        u.add_msg_player_or_npc(
                            m_bad, _("You're painfully electrocuted!"), _("<npcname> is shocked!"));
                        u.mod_pain(total_damage / 2);
                    } else {
                        u.add_msg_player_or_npc(
                            m_bad, _("You're shocked!"), _("<npcname> is shocked!"));
                    }
                } else {
                    u.add_msg_player_or_npc(
                        _("The electric cloud doesn't affect you."),
                        _("The electric cloud doesn't seem to affect <npcname>."));
                }
            }
        }
        if (ft == fd_fatigue) {
            // Assume the rift is on the ground for now to prevent issues with the player being
            // unable access vehicle controls on the same tile due to teleportation.
            if (!u.in_vehicle) {
                // Teleports you... somewhere.
                if (rng(0, 2) < cur.get_field_intensity() && u.is_player()) {
                    add_msg(m_bad, _("You're violently teleported!"));
                    u.hurtall(cur.get_field_intensity(), nullptr);
                    teleport::teleport(u);
                }
            }
        }
        // Why do these get removed???
        // Stepping on a shock vent shuts it down.
        if (ft == fd_shock_vent || ft == fd_acid_vent) { cur.set_field_intensity(0); }
        if (ft == fd_bees) {
            // Player is immune to bees while underwater.
            if (!u.is_underwater()) {
                const int intensity = cur.get_field_intensity();
                // Bees will try to sting you in random body parts, up to 8 times.
                for (int i = 0; i < rng(1, 7); i++) {
                    bodypart_id bp = u.get_random_body_part();
                    int sum_cover = 0;
                    for (const item* const& i : u.worn) {
                        if (i->covers(bp)) { sum_cover += i->get_coverage(bp); }
                    }
                    // Get stung if [clothing on a body part isn't thick enough (like t-shirt) OR
                    // clothing covers less than 100% of body part] AND clothing on affected body
                    // part has low environmental protection value
                    if ((u.get_armor_cut(bp) <= 1
                         || (sum_cover < 100 && x_in_y(100 - sum_cover, 100)))
                        && u.add_env_effect(effect_stung, bp.id(), intensity, 9_minutes)) {
                        u.add_msg_if_player(
                            m_bad, _("The bees sting you in %s!"),
                            body_part_name_accusative(bp->token));
                    }
                }
            }
        }
        if (ft == fd_incendiary) {
            // Mysterious incendiary substance melts you horribly.
            if (u.has_trait(trait_M_SKIN2) || u.has_trait(trait_M_SKIN3)
                || cur.get_field_intensity() == 1) {
                u.add_msg_player_or_npc(
                    m_bad, _("The incendiary burns you!"), _("The incendiary burns <npcname>!"));
                u.hurtall(rng(1, 3), nullptr);
            } else {
                u.add_msg_player_or_npc(
                    m_bad, _("The incendiary melts into your skin!"),
                    _("The incendiary melts into <npcname>s skin!"));
                u.add_effect(effect_onfire, 8_turns, body_part_torso);
                u.hurtall(rng(2, 6), nullptr);
            }
        }
        // Both gases are unhealthy and become deadly if you cross a related threshold.
        if (ft == fd_fungicidal_gas || ft == fd_insecticidal_gas) {
            // The gas won't harm you inside a vehicle.
            if (!inside) {
                // Full body suits protect you from the effects of the gas.
                if (!(u.worn_with_flag(STATIC(flag_id("GAS_PROOF")))
                      && u.get_env_resist(bodypart_id("mouth")) >= 15
                      && u.get_env_resist(bodypart_id("eyes")) >= 15)) {
                    const int intensity = cur.get_field_intensity();
                    bool inhaled =
                        u.add_env_effect(effect_poison, body_part_mouth, 5, intensity * 10_seconds);
                    if (u.has_trait(trait_THRESH_MYCUS) || u.has_trait(trait_THRESH_MARLOSS)
                        || (ft == fd_insecticidal_gas
                            && (u.get_highest_category() == mutation_category_id("INSECT")
                                || u.get_highest_category() == mutation_category_id("SPIDER")))) {
                        inhaled |= u.add_env_effect(
                            effect_badpoison, body_part_mouth, 5, intensity * 10_seconds);
                        u.hurtall(rng(intensity, intensity * 2), nullptr);
                        u.add_msg_if_player(m_bad, _("The %s burns your skin."), cur.name());
                    }

                    if (inhaled) {
                        u.add_msg_if_player(m_bad, _("The %s makes you feel sick."), cur.name());
                    }
                }
            }
        }
    }
}

auto map::creature_in_field(Creature& critter, const bool movement_only) -> void {
    static const auto effect_downed = efftype_id("downed");

    bool in_vehicle = false;
    bool inside_vehicle = false;
    player* u = critter.as_player();
    if (critter.is_monster() && !movement_only) {
        monster_in_field(*static_cast<monster*>(&critter));
    } else {
        if (u) {
            in_vehicle = u->in_vehicle;
            // If we are in a vehicle figure out if we are inside (reduces effects usually)
            // and what part of the vehicle we need to deal with.
            if (in_vehicle) {
                if (const optional_vpart_position vp = veh_at(u->bub_pos())) {
                    if (vp->is_inside()) { inside_vehicle = true; }
                    if (vp->part_with_feature(VPFLAG_NOFIELDS, true)) {
                        // Same as just skipping each time in the loop below
                        return;
                    }
                }
            }
            if (!movement_only) { player_in_field(*u); }
        }
    }

    field& curfield = get_field(critter.bub_pos());
    for (auto& field_entry_it : curfield) {
        field_entry& cur_field_entry = field_entry_it.second;
        if (!cur_field_entry.is_field_alive()) { continue; }
        const field_type_id cur_field_id = cur_field_entry.get_field_type();

        for (const auto& fe : cur_field_entry.field_effects()) {
            const auto slipping = fe.id == effect_downed && critter.as_character() != nullptr;
            if (slipping != movement_only) { continue; }
            if (in_vehicle && fe.immune_in_vehicle) { continue; }
            if (inside_vehicle && fe.immune_inside_vehicle) { continue; }
            if (!inside_vehicle && fe.immune_outside_vehicle) { continue; }
            if (in_vehicle && !one_in(fe.chance_in_vehicle)) { continue; }
            if (inside_vehicle && !one_in(fe.chance_inside_vehicle)) { continue; }
            if (!inside_vehicle && !one_in(fe.chance_outside_vehicle)) { continue; }

            const effect field_fx = fe.get_effect();
            if (critter.is_immune_field(cur_field_id)
                || critter.is_immune_effect(field_fx.get_id())) {
                continue;
            }
            if (field_fx.get_id() == effect_downed) {
                if (monster* const mon = critter.as_monster();
                    mon != nullptr
                    && (mon->digs() || mon->flies() || mon->digging() || veh_at(mon->bub_pos())
                        || mon->has_flag(MF_NO_SLIP))) {
                    continue;
                }
            }
            bool effect_added = false;
            if (fe.is_environmental) {
                effect_added =
                    critter.add_env_effect(fe.id, fe.bp, fe.intensity, fe.get_duration());
            } else {
                effect_added = true;
                critter.add_effect(field_fx);
            }
            if (effect_added) {
                critter.add_msg_player_or_npc(
                    fe.env_message_type, fe.get_message(), fe.get_message_npc());
            }
        }
    }
}

void map::monster_in_field(monster& z) {
    if (z.digging()) {
        // Digging monsters are immune to fields
        return;
    }
    if (veh_at(z.bub_pos())) {
        // FIXME: Immune when in a vehicle for now.
        return;
    }
    field& curfield = get_field(z.bub_pos());

    int dam = 0;
    // Iterate through all field effects on this tile.
    // Do not remove the field with remove_field, instead set it's intensity to 0. It will be
    // removed later by the field processing, which will also adjust field_count accordingly.
    for (auto& field_list_it : curfield) {
        field_entry& cur = field_list_it.second;
        if (!cur.is_field_alive()) { continue; }
        const field_type_id cur_field_type = cur.get_field_type();
        if (cur_field_type == fd_web) {
            if (!z.has_flag(MF_WEBWALK)) {
                z.add_effect(effect_webbed, 1_turns, bodypart_str_id::NULL_ID(),
                             cur.get_field_intensity());
                cur.set_field_intensity(0);
            }
        }
        if (cur_field_type == fd_acid) {
            if (!z.flies()) {
                const int d = rng(cur.get_field_intensity(), cur.get_field_intensity() * 3);
                z.deal_damage(nullptr, bodypart_id("torso"), damage_instance(DT_ACID, d));
                z.check_dead_state();
                if (d > 0) { z.add_effect(effect_corroding, 1_turns * rng(d / 2, d * 2)); }
            }
        }
        if (cur_field_type == fd_sap) {
            z.moves -= cur.get_field_intensity() * 5;
            cur.set_field_intensity(cur.get_field_intensity() - 1);
        }
        if (cur_field_type == fd_sludge) {
            if (!z.digs() && !z.flies() && !z.has_flag(MF_SLUDGEPROOF)) {
                z.moves -= cur.get_field_intensity() * 300;
                cur.set_field_intensity(0);
            }
        }
        if (cur_field_type == fd_fire) {
            // TODO: MATERIALS Use fire resistance
            if (z.has_flag(MF_FIREPROOF) || z.has_flag(MF_FIREY)) { return; }
            // TODO: Replace the section below with proper json values
            if (z.made_of_any(Creature::cmat_flesh)) { dam += 3; }
            if (z.made_of(material_id("veggy"))) { dam += 12; }
            if (z.made_of(LIQUID) || z.made_of_any(Creature::cmat_flammable)) { dam += 20; }
            if (z.made_of_any(Creature::cmat_flameres)) { dam += -20; }
            if (z.flies()) { dam -= 15; }
            dam -= z.get_armor_type(DT_HEAT, bodypart_id("torso"));

            if (cur.get_field_intensity() == 1) {
                dam += rng(2, 6);
            } else if (cur.get_field_intensity() == 2) {
                dam += rng(6, 12);
                if (!z.flies()) {
                    z.moves -= 20;
                    if (dam > 0) { z.add_effect(effect_onfire, 1_turns * rng(dam / 2, dam * 2)); }
                }
            } else if (cur.get_field_intensity() == 3) {
                dam += rng(10, 20);
                if (!z.flies() || one_in(3)) {
                    z.moves -= 40;
                    if (dam > 0) { z.add_effect(effect_onfire, 1_turns * rng(dam / 2, dam * 2)); }
                }
            }
        }
        if (cur_field_type == fd_smoke) {
            if (!z.has_flag(MF_NO_BREATHE)) {
                if (cur.get_field_intensity() == 3) { z.moves -= rng(10, 20); }
                // Plants suffer from smoke even worse
                if (z.made_of(material_id("veggy"))) {
                    z.moves -= rng(1, cur.get_field_intensity() * 12);
                }
            }
        }
        if (cur_field_type == fd_tear_gas) {
            if (z.made_of_any(Creature::cmat_fleshnveg) && !z.has_flag(MF_NO_BREATHE)) {
                if (cur.get_field_intensity() == 3) {
                    z.add_effect(effect_stunned, rng(1_minutes, 2_minutes));
                    dam += rng(4, 10);
                } else if (cur.get_field_intensity() == 2) {
                    z.add_effect(effect_stunned, rng(5_turns, 10_turns));
                    dam += rng(2, 5);
                } else {
                    z.add_effect(effect_stunned, rng(1_turns, 5_turns));
                }
                if (z.made_of(material_id("veggy"))) {
                    z.moves -= rng(cur.get_field_intensity() * 5, cur.get_field_intensity() * 12);
                    dam += cur.get_field_intensity() * rng(8, 14);
                }
                if (z.has_flag(MF_SEES)) {
                    z.add_effect(effect_blind, cur.get_field_intensity() * 8_turns);
                }
            }
        }
        if (cur_field_type == fd_relax_gas) {
            if (z.made_of_any(Creature::cmat_fleshnveg) && !z.has_flag(MF_NO_BREATHE)) {
                z.add_effect(
                    effect_stunned,
                    rng(cur.get_field_intensity() * 4_turns, cur.get_field_intensity() * 8_turns));
            }
        }
        if (cur_field_type == fd_dazzling) {
            if (z.has_flag(MF_SEES) && !z.has_flag(MF_ELECTRONIC)) {
                z.add_effect(effect_blind, cur.get_field_intensity() * 12_turns);
                z.add_effect(effect_stunned, cur.get_field_intensity() * rng(5_turns, 12_turns));
            }
        }
        if (cur_field_type == fd_toxic_gas) {
            if (!z.has_flag(MF_NO_BREATHE)) {
                dam += cur.get_field_intensity();
                z.moves -= cur.get_field_intensity();
            }
        }
        if (cur_field_type == fd_nuke_gas) {
            if (!z.has_flag(MF_NO_BREATHE)) {
                if (cur.get_field_intensity() == 3) {
                    z.moves -= rng(60, 120);
                    dam += rng(30, 50);
                } else if (cur.get_field_intensity() == 2) {
                    z.moves -= rng(20, 50);
                    dam += rng(10, 25);
                } else {
                    z.moves -= rng(0, 15);
                    dam += rng(0, 12);
                }
                if (z.made_of(material_id("veggy"))) {
                    z.moves -= rng(cur.get_field_intensity() * 5, cur.get_field_intensity() * 12);
                    dam *= cur.get_field_intensity();
                }
            }
        }
        if (cur_field_type == fd_flame_burst) {
            // TODO: MATERIALS Use fire resistance
            if (z.has_flag(MF_FIREPROOF) || z.has_flag(MF_FIREY)) { return; }
            if (z.made_of_any(Creature::cmat_flesh)) { dam += 3; }
            if (z.made_of(material_id("veggy"))) { dam += 12; }
            if (z.made_of(LIQUID) || z.made_of_any(Creature::cmat_flammable)) { dam += 50; }
            if (z.made_of_any(Creature::cmat_flameres)) { dam += -25; }
            dam += rng(0, 8);
            z.moves -= 20;
        }
        if (cur_field_type == fd_electricity) {
            // We don't want to increase dam, but deal a separate hit so that it can apply effects
            z.deal_damage(nullptr, bodypart_id("torso"),
                          damage_instance(DT_ELECTRIC, rng(1, cur.get_field_intensity() * 3)));
        }
        if (cur_field_type == fd_fatigue) {
            if (rng(0, 2) < cur.get_field_intensity()) {
                dam += cur.get_field_intensity();
                teleport::teleport(z);
            }
        }
        if (cur_field_type == fd_incendiary) {
            // TODO: MATERIALS Use fire resistance
            if (z.has_flag(MF_FIREPROOF) || z.has_flag(MF_FIREY)) { return; }
            if (z.made_of_any(Creature::cmat_flesh)) { dam += 3; }
            if (z.made_of(material_id("veggy"))) { dam += 12; }
            if (z.made_of(LIQUID) || z.made_of_any(Creature::cmat_flammable)) { dam += 20; }
            if (z.made_of_any(Creature::cmat_flameres)) { dam += -5; }

            if (cur.get_field_intensity() == 1) {
                dam += rng(2, 6);
            } else if (cur.get_field_intensity() == 2) {
                dam += rng(6, 12);
                z.moves -= 20;
                if (!z.made_of(LIQUID) && !z.made_of_any(Creature::cmat_flameres)) {
                    z.add_effect(effect_onfire, rng(8_turns, 12_turns));
                }
            } else if (cur.get_field_intensity() == 3) {
                dam += rng(10, 20);
                z.moves -= 40;
                if (!z.made_of(LIQUID) && !z.made_of_any(Creature::cmat_flameres)) {
                    z.add_effect(effect_onfire, rng(12_turns, 16_turns));
                }
            }
        }
        if (cur_field_type == fd_fungal_haze) {
            if (!z.type->in_species(FUNGUS) && !z.type->has_flag(MF_NO_BREATHE)
                && !z.make_fungus()) {
                // Don't insta-kill jabberwocks, that's silly
                const int intensity = cur.get_field_intensity();
                z.moves -= rng(10 * intensity, 30 * intensity);
                dam += rng(0, 10 * intensity);
            }
        }
        if (cur_field_type == fd_fungicidal_gas) {
            if (z.type->in_species(FUNGUS)) {
                const int intensity = cur.get_field_intensity();
                z.moves -= rng(10 * intensity, 30 * intensity);
                dam += rng(4, 7 * intensity);
            }
        }
        if (cur_field_type == fd_insecticidal_gas) {
            if (z.type->in_species(INSECT) || z.type->in_species(SPIDER)) {
                const int intensity = cur.get_field_intensity();
                z.moves -= rng(10 * intensity, 30 * intensity);
                dam += rng(4, 7 * intensity);
            }
        }
    }

    if (dam > 0) {
        z.apply_damage(nullptr, bodypart_id("torso"), dam, true);
        z.check_dead_state();
    }
}

void map::emit_field(const tripoint_bub_ms& pos, const emit_id& src, float mul) {
    if (!src.is_valid()) { return; }

    const float chance = src->chance() * mul;
    if (src.is_valid() && x_in_y(chance, 100)) {
        const int qty = chance > 100.0f ? roll_remainder(src->qty() * chance / 100.0f) : src->qty();
        propagate_field(pos, src->field(), qty, src->intensity());
    }
}

namespace {

static constexpr auto max_visual_spill_tiles = 90;

struct spilled_liquid_field_candidate {
    int distance = 0;
    tripoint_bub_ms pos = tripoint_bub_ms::zero();
};

static constexpr std::array<std::pair<int, int>, 8> spilled_liquid_adjacent_offsets = {{
    {-1, 0},
    {1, 0},
    {0, -1},
    {0, 1},
    {1, -1},
    {-1, 1},
    {-1, -1},
    {1, 1},
}};
} // namespace

void map::spill_liquid_field(const tripoint_bub_ms& center, const item& liquid) {
    namespace ranges = std::ranges;

    const auto type = liquid.type->spill_field;
    const auto max_field_intensity = type.obj().get_max_intensity();
    const auto max_visual_amount = max_visual_spill_tiles * max_field_intensity;
    static constexpr auto spill_tile_volume = 1_liter;
    const auto spill_tiles = divide_round_up(
        units::to_milliliter(liquid.volume()), units::to_milliliter(spill_tile_volume));
    const auto amount = static_cast<int>(std::max<decltype(spill_tiles)>(1, spill_tiles));
    if (amount <= 0) { return; }

    auto frontier = std::queue<tripoint_bub_ms>();
    auto visited = std::set<tripoint_bub_ms>();
    auto spill_tiles_seen = std::set<tripoint_bub_ms>();
    auto spill_tiles_to_fill = std::vector<tripoint_bub_ms>();
    auto candidates_seen = std::set<tripoint_bub_ms>();
    auto candidates = std::vector<spilled_liquid_field_candidate>();
    auto represented_amount = 0;
    const auto sort_spill_tiles = [&]() {
        ranges::
            sort(spill_tiles_to_fill, [&](const tripoint_bub_ms& lhs, const tripoint_bub_ms& rhs) {
                return std::tuple(rl_dist(center, lhs), lhs.x(), lhs.y(), lhs.z())
                     < std::tuple(rl_dist(center, rhs), rhs.x(), rhs.y(), rhs.z());
            });
    };
    const auto sort_candidates = [&]() {
        ranges::sort(candidates, [&](const spilled_liquid_field_candidate& lhs,
                                     const spilled_liquid_field_candidate& rhs) {
            return std::tuple(lhs.distance, lhs.pos.x(), lhs.pos.y(), lhs.pos.z())
                 < std::tuple(rhs.distance, rhs.pos.x(), rhs.pos.y(), rhs.pos.z());
        });
    };
    const auto add_candidate =
        [&](const tripoint_bub_ms& current, const tripoint_bub_ms& adjacent) {
            if (spill_tiles_seen.contains(adjacent) || candidates_seen.contains(adjacent)
                || impassable(adjacent) || obstructed_by_vehicle_rotation(current, adjacent)) {
                return;
            }

            candidates_seen.insert(adjacent);
            candidates.push_back({
                .distance = rl_dist(center, adjacent),
                .pos = adjacent,
            });
        };
    const auto expand_candidates = [&](const tripoint_bub_ms& current) {
        for (const auto& [dx, dy] : spilled_liquid_adjacent_offsets) {
            const auto adjacent = current + point(dx, dy);
            if (get_field(adjacent, type) != nullptr) { continue; }
            add_candidate(current, adjacent);
        }
    };

    if (get_field(center, type) != nullptr) {
        frontier.push(center);
        while (!frontier.empty()) {
            const auto current = frontier.front();
            frontier.pop();
            if (visited.contains(current)) { continue; }
            visited.insert(current);

            const auto* existing_field = get_field(current, type);
            if (existing_field == nullptr) { continue; }
            spill_tiles_seen.insert(current);
            spill_tiles_to_fill.push_back(current);
            represented_amount += existing_field->get_field_intensity();

            for (const auto& [dx, dy] : spilled_liquid_adjacent_offsets) {
                const auto adjacent = current + point(dx, dy);
                if (get_field(adjacent, type) != nullptr) {
                    if (!visited.contains(adjacent)) { frontier.push(adjacent); }
                    continue;
                }
                add_candidate(current, adjacent);
            }
        }
    } else {
        candidates_seen.insert(center);
        candidates.push_back({
            .distance = 0,
            .pos = center,
        });
    }

    sort_spill_tiles();
    const auto target_amount = std::min(represented_amount + amount, max_visual_amount);
    while (represented_amount < target_amount) {
        auto changed = false;
        for (const auto& tile : spill_tiles_to_fill) {
            auto* existing_field = get_field(tile, type);
            if (existing_field == nullptr
                || existing_field->get_field_intensity() >= max_field_intensity) {
                continue;
            }
            mod_field_intensity(tile, type, 1);
            represented_amount++;
            changed = true;
            if (represented_amount >= target_amount) { break; }
        }
        if (represented_amount >= target_amount) { break; }
        if (spill_tiles_to_fill.size() < max_visual_spill_tiles && !candidates.empty()) {
            sort_candidates();
            const auto candidate = candidates.front();
            candidates.erase(candidates.begin());
            if (add_field(candidate.pos, type, 1)) {
                represented_amount++;
                changed = true;
                spill_tiles_seen.insert(candidate.pos);
                spill_tiles_to_fill.push_back(candidate.pos);
                sort_spill_tiles();
                expand_candidates(candidate.pos);
            }
        }
        if (!changed) { break; }
    }
}

void map::propagate_field(
    const tripoint_bub_ms& center, const field_type_id& type, int amount, int max_intensity) {
    using gas_blast = std::pair<float, tripoint_bub_ms>;
    std::priority_queue<gas_blast, std::vector<gas_blast>, pair_greater_cmp_first> open;
    std::set<tripoint_bub_ms> closed;
    open.emplace(0.0f, center);

    const bool not_gas = type.obj().phase != GAS;

    while (amount > 0 && !open.empty()) {
        if (closed.contains(open.top().second)) {
            open.pop();
            continue;
        }

        // All points with equal gas intensity should propagate at the same time
        std::list<gas_blast> gas_front;
        gas_front.push_back(open.top());
        const int cur_intensity = get_field_intensity(open.top().second, type);
        open.pop();
        while (!open.empty() && get_field_intensity(open.top().second, type) == cur_intensity) {
            if (!closed.contains(open.top().second)) { gas_front.push_back(open.top()); }

            open.pop();
        }

        int increment = std::max<int>(1, amount / gas_front.size());

        while (!gas_front.empty()) {
            gas_blast gp = random_entry_removed(gas_front);
            closed.insert(gp.second);
            const int cur_intensity = get_field_intensity(gp.second, type);
            if (cur_intensity < max_intensity) {
                const int bonus = std::min(max_intensity - cur_intensity, increment);
                mod_field_intensity(gp.second, type, bonus);
                amount -= bonus;
            } else {
                amount--;
            }

            if (amount <= 0) { return; }

            static const std::array<int, 8> x_offset = {{-1, 1, 0, 0, 1, -1, -1, 1}};
            static const std::array<int, 8> y_offset = {{0, 0, -1, 1, -1, 1, -1, 1}};
            for (size_t i = 0; i < 8; i++) {
                auto pt = gp.second + point(x_offset[i], y_offset[i]);
                if (closed.contains(pt)) { continue; }

                if (impassable(pt) && (not_gas || !has_flag(TFLAG_PERMEABLE, pt))) {
                    closed.insert(pt);
                    continue;
                }
                if (!obstructed_by_vehicle_rotation(gp.second, pt)) {
                    open.emplace(static_cast<float>(rl_dist(center, pt)), pt);
                }
            }
        }
    }
}
