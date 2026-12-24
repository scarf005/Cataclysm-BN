#include "catalua/lua_tiles.h"

#include "catalua/catalua_coord.h"
#include "catalua_sol.h"

#include <cstddef>
#include <iterator>
#include <stdexcept>

auto cata::read_tiles(const sol::object& list) -> std::vector<tripoint_bub_ms> {
    const auto refuse = [] [[noreturn]] {
        throw std::invalid_argument("expected a list of TripointBubMs");
    };
    if (list.get_type() != sol::type::table) { refuse(); }
    const auto entries = list.as<sol::table>();
    auto result = std::vector<tripoint_bub_ms>{};
    for (auto i = std::size_t{1}; i <= entries.size(); ++i) {
        const auto pos = cata::detail::lua_coords::as_cpp<tripoint_bub_ms>(
            entries.get<sol::object>(i));
        if (!pos) { refuse(); }
        result.push_back(*pos);
    }
    // A table with named entries is not a list.
    if (static_cast<std::size_t>(std::distance(entries.begin(), entries.end())) != result.size()) {
        refuse();
    }
    return result;
}
