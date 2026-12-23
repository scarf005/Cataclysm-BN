#pragma once

#include "omdata.h"
#include "type_id.h"

#include <set>
#include <string>
#include <vector>

class JsonObject;
class JsonIn;
struct overmap_location;

enum class overmap_connection_layout { city, p2p, last };

template <> struct enum_traits<overmap_connection_layout> {
    static constexpr overmap_connection_layout last = overmap_connection_layout::last;
};

class overmap_connection {
public:
    class subtype {
        friend overmap_connection;

    public:
        enum class flag { orthogonal };

    public:
        oter_type_str_id terrain;

        int basic_cost = 0;

        int weight = 1;

        auto allows_terrain(const oter_id& oter) const -> bool;
        void load(const JsonObject& jo);
        void deserialize(JsonIn& jsin);

    private:
        std::set<overmap_location_id> locations;
        std::set<flag> flags;
    };

public:
    auto allows_terrain(const oter_id& ground) const -> bool;
    auto has(const oter_id& oter) const -> bool;

    void load(const JsonObject& jo, const std::string& src);
    void check() const;

public:
    overmap_connection_id id;
    bool was_loaded = false;

    oter_type_str_id default_terrain;

private:
    overmap_connection_layout layout;
    std::vector<subtype> subtypes;
};

namespace overmap_connections {

auto guess_for(const oter_type_id& oter) -> overmap_connection_id;
auto guess_for(const oter_id& oter) -> overmap_connection_id;

} // namespace overmap_connections
