#include "vehicle/vehicle_group.h"

#include "debug.h"
#include "json.h"
#include "map/map.h"
#include "mapgen/mapgen_constructor.h"
#include "options.h"
#include "veh_type.h"

#include <utility>

std::unordered_map<vgroup_id, VehicleGroup> vgroups;

/** @relates string_id */
template <> auto string_id<VehicleGroup>::obj() const -> const VehicleGroup& {
    const auto iter = vgroups.find(*this);
    if (iter == vgroups.end()) {
        debugmsg("invalid vehicle group id %s", c_str());
        static const VehicleGroup dummy{};
        return dummy;
    }
    return iter->second;
}

/** @relates string_id */
template <> auto string_id<VehicleGroup>::is_valid() const -> bool {
    return vgroups.contains(*this);
}

void VehicleGroup::load(const JsonObject& jo) {
    VehicleGroup& group = vgroups[vgroup_id(jo.get_string("id"))];

    for (JsonArray pair : jo.get_array("vehicles")) {
        group.add_vehicle(vproto_id(pair.get_string(0)), pair.get_int(1));
    }
}

void VehicleGroup::finalize() {
    const auto& blacklist = vehicle_prototype::get_vehicle_blacklist();
    for (auto& vgroup : vgroups) {
        const auto vehs = vgroup.second.vehicles;
        int count = 0;
        for (const auto& vproto : vehs) {
            if (!vproto.obj.is_null() && vproto.obj.is_valid() && blacklist.contains(vproto.obj)) {
                vgroup.second.vehicles.erase(vgroup.second.vehicles.begin() + count);
                count--;
            }
            count++;
        }
    }
}

void VehicleGroup::check() {
    for (const auto& vgroup : vgroups) {
        for (const auto& veh : vgroup.second.vehicles) {
            if (!veh.obj.is_valid()) {
                debugmsg("Invalid vehicle %s in Vehicle Group %s", veh.obj, vgroup.first);
            }
        }
    }
}
void VehicleGroup::reset() { vgroups.clear(); }
