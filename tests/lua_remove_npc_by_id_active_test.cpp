#include "catch/catch.hpp"

#include "avatar.h"
#include "catalua.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "game.h"
#include "npc.h"
#include "player_helpers.h"
#include "state_helpers.h"

#include <string>

TEST_CASE("lua_remove_npc_by_id_removes_loaded_npc", "[pr_review_remove_npc_active]") {
    clear_all_state();
    sol::state lua = make_lua_state();

    const auto pos = get_avatar().bub_pos() + tripoint(3, 0, 0);
    npc& guy = spawn_npc(pos, "test_talker");
    const character_id id = guy.getID();
    lua["test_id"] = id;
    REQUIRE(g->critter_at<npc>(pos) != nullptr);

    const auto res =
        lua.safe_script("return gapi.remove_npc_by_id(test_id)", sol::script_pass_on_error);
    std::string err;
    if (!res.valid()) { err = sol::error(res).what(); }
    INFO(err);
    REQUIRE(res.valid());
    CHECK(res.get<bool>());

    // The NPC is gone from the overmapbuffer, so it must not stay loaded on the map either.
    CHECK(g->find_npc(id) == nullptr);
    CHECK(g->critter_at<npc>(pos) == nullptr);
    CHECK(g->critter_by_id<npc>(id) == nullptr);
    clear_all_state();
}
