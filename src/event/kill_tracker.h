#pragma once

#include "event/event_bus.h"
#include "type_id.h"

#include <map>
#include <string>
#include <vector>

class JsonIn;
class JsonOut;
namespace cata {
class event;
} // namespace cata

class kill_tracker: public event_subscriber {
public:
    /**
     * @param xp_allowed can be set to false to disable Stats Through Kills regardless of game
     * options. Intended to be used when creating multiple kill_trackers, so they don't all grant
     * XP.
     */
    kill_tracker(bool xp_allowed = true);
    /// The copy has the same kills. It is not subscribed to the bus of the other one.
    kill_tracker(const kill_tracker& other)
        : event_subscriber(),
          xp_allowed(other.xp_allowed),
          kills(other.kills),
          npc_kills(other.npc_kills) {}
    void reset(const std::map<mtype_id, int>& kills, const std::vector<std::string>& npc_kills);
    /** returns the number of kills of the given mon_id by the player. */
    auto kill_count(const mtype_id&) const -> int;
    /** returns the number of kills of the given monster species by the player. */
    auto kill_count(const species_id&) const -> int;
    auto monster_kill_count() const -> int;
    auto npc_kill_count() const -> int;
    // returns player's "kill xp" for monsters via STK
    auto kill_xp() const -> int;

    auto get_kills_text() const -> std::string;

    void clear();

    void notify(const cata::event&) override;
    /** directly adds a monster kill to the tracker, bypassing the event bus. */
    void add_monster(mtype_id);
    /** directly adds an NPC kill to the tracker, bypassing the event bus. */
    void add_npc(std::string);

    void serialize(JsonOut&) const;
    void deserialize(JsonIn&);

private:
    bool xp_allowed;
    auto option_xp() const -> bool;
    std::map<mtype_id, int> kills;      // player's kill count
    std::vector<std::string> npc_kills; // names of NPCs the player killed
};
