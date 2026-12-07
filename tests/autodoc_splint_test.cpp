#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "flag.h"
#include "iexamine.h"
#include "item.h"
#include "map/map.h"
#include "state_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <array>

/// Checks that the autodoc keeps its arm splint when the patient cannot wear it.
/// A patient in power armor cannot wear splints, so the splint must stay in the supply. The test
/// gives a patient in power armor a broken left arm, puts one arm splint next to the patient and
/// runs the autodoc splint step.
TEST_CASE("keeps_autodoc_splints_the_patient_cannot_wear", "[iexamine][autodoc]") {
    clear_all_state();
    auto& patient = get_avatar();
    patient.add_worn(item::spawn("test_power_armor_frame"));
    patient.set_part_hp_cur(bodypart_id("arm_l"), 0);
    patient.add_effect(efftype_id("disabled"), 1_days, bodypart_str_id("arm_l"));
    REQUIRE(patient.is_limb_broken(bodypart_id("arm_l")));

    const auto examp = patient.bub_pos() + tripoint_rel_ms::east();
    auto& here = get_map();
    here.add_item(examp, item::spawn("arm_splint"));

    iexamine::autodoc_splint_limbs(patient, examp);

    CHECK(here.i_at(examp).size() == 1);
    CHECK_FALSE(patient.worn_with_flag(flag_SPLINT, bodypart_id("arm_l")));
    clear_all_state();
}

/// Checks that the autodoc still splints a patient who can wear the splint.
/// The test gives a patient without armor a broken left arm, puts one arm splint next to the
/// patient and expects the patient to wear it and the floor to be empty.
TEST_CASE("splints_a_broken_arm_from_the_autodoc_supply", "[iexamine][autodoc]") {
    clear_all_state();
    auto& patient = get_avatar();
    patient.set_part_hp_cur(bodypart_id("arm_l"), 0);
    patient.add_effect(efftype_id("disabled"), 1_days, bodypart_str_id("arm_l"));

    const auto examp = patient.bub_pos() + tripoint_rel_ms::east();
    auto& here = get_map();
    here.add_item(examp, item::spawn("arm_splint"));

    iexamine::autodoc_splint_limbs(patient, examp);

    CHECK(here.i_at(examp).empty());
    CHECK(patient.worn_with_flag(flag_SPLINT, bodypart_id("arm_l")));
    clear_all_state();
}

/// Checks that the autodoc heals a broken arm that wears the only splint.
/// With both arms broken, the one splint can end up on the second arm. That arm was not healed
/// because the supply was empty when the autodoc reached it. The test breaks both arms, puts one
/// arm splint next to the patient and expects the splinted arm at half its maximum HP.
TEST_CASE("heals_the_arm_that_wears_the_only_autodoc_splint", "[iexamine][autodoc]") {
    clear_all_state();
    auto& patient = get_avatar();
    const auto arms = std::array{bodypart_id("arm_l"), bodypart_id("arm_r")};
    for (const auto& arm : arms) {
        patient.set_part_hp_cur(arm, 0);
        patient.add_effect(efftype_id("disabled"), 1_days, arm.id());
    }

    const auto examp = patient.bub_pos() + tripoint_rel_ms::east();
    auto& here = get_map();
    here.add_item(examp, item::spawn("arm_splint"));

    iexamine::autodoc_splint_limbs(patient, examp);

    const auto splinted = std::ranges::find_if(arms, [&](const auto& arm) {
        return patient.worn_with_flag(flag_SPLINT, arm);
    });
    REQUIRE(splinted != arms.end());
    CHECK(patient.get_part_hp_cur(*splinted) == patient.get_part_hp_max(*splinted) / 2);
    clear_all_state();
}
