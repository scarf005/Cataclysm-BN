#include "catalua/monster_death_bindings.h"

#include "catalua/catalua_coord.h"
#include "catalua_bindings_utils.h"
#include "catalua_luna.h"
#include "catalua_luna_doc.h"
#include "coordinates.h"
#include "map/map.h"
#include "mondeath.h"
#include "monster.h"
#include "mtype.h"
#include "type_id.h"

#include <string>
#include <vector>

auto cata::detail::reg_monster_deaths(sol::usertype<map>& ut) -> void {
    DOC("Lets out a field once, as a monster or a furniture with this emission would. The field flows on to the tiles around when one is full.");
    DOC_PARAMS("pos: TripointBubMs", "emission: FieldEmitId");
    luna::set_fx(
        ut, "emit_field", [](map& m, const tripoint_bub_ms& pos, const emit_id& emission) -> void {
            m.emit_field(pos, emission);
        });
}

auto cata::detail::reg_monster_deaths(sol::usertype<monster>& ut) -> void {
    DOC("Leaves what most monsters leave when they die: blood and a corpse, or only gore and chunks if the blow was far too strong. Tells the player that the monster dies. Does not kill it, so call it from a function in `game.monster_death_functions`.");
    luna::set_fx(ut, "leave_corpse", [](monster& m) -> void { mdeath::normal(m); });
    DOC("Leaves what robots leave when they die: the item with the id of the robot after `broken_`, and its ammo if it drops that. Tells the player that the robot collapses. Does not kill it, so call it from a function in `game.monster_death_functions`.");
    luna::set_fx(ut, "leave_wreck", [](monster& m) -> void { mdeath::broken(m); });
}

auto cata::detail::reg_monster_deaths(sol::usertype<mtype>& ut) -> void {
    DOC("The ids of what happens when a monster of this type dies, from its `death_function` in JSON.");
    luna::set_fx(ut, "get_death_functions", [](const mtype& type) -> std::vector<std::string> {
        return type.dies;
    });
}
