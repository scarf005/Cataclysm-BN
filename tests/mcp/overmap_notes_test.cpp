#include "avatar.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "filesystem.h"
#include "game.h"
#include "overmap/overmap.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "state_helpers.h"
#include "type_id.h"
#include "world.h"

#include <string>

namespace {

/// A dimension of this test alone, gone with its overmaps and notes at the end. The server keeps
/// notes that are not saved while the world is open, so a shared one would pass them on.
struct own_dimension {
    explicit own_dimension(const std::string& name): id("notes_" + name + get_pid_string()) {}
    own_dimension(const own_dimension&) = delete;
    auto operator=(const own_dimension&) -> own_dimension& = delete;
    ~own_dimension() {
        unload_overmapbuffer_dimension(id);
        g->get_active_world()->delete_dimension_data(id.str());
    }
    auto buffer() const -> overmapbuffer& { return get_overmapbuffer(id); }
    /// Put the overmap of `at` in the save.
    auto save(const tripoint_abs_omt& at) const -> void {
        g->get_active_world()->start_save_tx();
        buffer().get_om_global(at).om->save(id);
        g->get_active_world()->commit_save_tx();
    }
    /// Drop the overmaps from memory, as travel to another dimension does.
    auto forget() const -> void { unload_overmapbuffer_dimension(id); }

    dimension_id id;
};

constexpr auto first = tripoint_abs_omt(10, 20, 0);
constexpr auto second = tripoint_abs_omt(12, 20, 0);

} // namespace

/// A saved overmap that is not open must open for a question or a deletion, in every dimension.
/// The game looked for it in the dimension of the player and answered that there is no note.
TEST_CASE("a saved overmap of another dimension opens for its notes", "[overmap][notes]") {
    clear_all_state();
    const auto dim = own_dimension("closed");
    dim.buffer().add_note(first, "cache");
    dim.save(first);

    dim.forget();
    CHECK(dim.buffer().note(first) == "cache");
    dim.forget();
    dim.buffer().delete_note(first);
    CHECK_FALSE(dim.buffer().has_note(first));
}
