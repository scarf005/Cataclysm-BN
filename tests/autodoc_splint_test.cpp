#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "flag.h"
#include "iexamine.h"
#include "item.h"
#include "map/map.h"
#include "state_helpers.h"
#include "type_id.h"

/// Checks that the autodoc keeps its arm splint when the patient cannot wear it (#7810).
/// A patient in power armor cannot wear splints, so the splint must stay in the supply. A patient
/// without armor wears it.
/// How: give the patient a broken left arm, put one arm splint next to the patient and run the
/// autodoc splint step, with and without power armor.
TEST_CASE("keeps_autodoc_splints_the_patient_cannot_wear", "[iexamine][autodoc]") {
    const auto in_power_armor = GENERATE(false, true);
    CAPTURE(in_power_armor);
    clear_all_state();
    auto& patient = get_avatar();
    if (in_power_armor) { patient.add_worn(item::spawn("test_power_armor_frame")); }
    patient.set_part_hp_cur(bodypart_id("arm_l"), 0);
    patient.add_effect(efftype_id("disabled"), 1_days, bodypart_str_id("arm_l"));
    REQUIRE(patient.is_limb_broken(bodypart_id("arm_l")));

    const auto examp = patient.bub_pos() + tripoint_rel_ms::east();
    auto& here = get_map();
    here.add_item(examp, item::spawn("arm_splint"));

    iexamine::autodoc_splint_limbs(patient, examp);

    CHECK(here.i_at(examp).size() == (in_power_armor ? 1 : 0));
    CHECK(patient.worn_with_flag(flag_SPLINT, bodypart_id("arm_l")) == !in_power_armor);
    clear_all_state();
}
