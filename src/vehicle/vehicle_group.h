#pragma once

#include "type_id.h"
#include "utils/string_id.h"
#include "weighted_list.h"

#include <unordered_map>

class JsonObject;
class VehicleGroup;

extern std::unordered_map<vgroup_id, VehicleGroup> vgroups;

/**
 * This class is used to group vehicles together into groups in much the same way as
 *  item groups work.
 */
class VehicleGroup {
public:
    VehicleGroup() = default;

    void add_vehicle(const vproto_id& type, const int& probability) {
        vehicles.add(type, probability);
    }

    auto pick() const -> const vproto_id& { return *vehicles.pick(); }

    static void load(const JsonObject& jo);
    static void reset();
    static void check();
    static void finalize();

private:
    weighted_int_list<vproto_id> vehicles;
};
