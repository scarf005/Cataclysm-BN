#pragma once

#include <map>
#include <nlohmann/json_fwd.hpp>
#include <string>
#include <vector>

class JsonObject;
class JsonOut;
class event_subscriber;
class kill_tracker;

/// What a game remembers: statistics, achievements, the memorial log and the diary.
///
/// exp-server keeps them, decides what an event means for them and describes their screens. The
/// engine collects what happens and sends it in order, once a turn if there is anything and before
/// a save, a screen and the end of the game. A failed request ends the program, so the last save
/// stands.
namespace records {

/// The state in a save, as text. Empty for what the save does not have.
struct pieces {
    std::string stats = {};
    std::string achievements = {};
    /// The memorial log as BN keeps it, in the language of the player.
    std::string log = {};
    /// The same lines for any language. A version of BN without exp-server does not have them.
    std::string lines = {};
    std::string diary = {};
};

/// Takes the events of the game. It must come after the tracker of kills.
auto subscriber() -> event_subscriber&;

/// Keep a definition of the data files.
auto load_definition(const JsonObject& definition) -> void;
auto reset_definitions() -> void;
/// Send the definitions and report what is wrong with them.
auto check_definitions() -> void;

/// Forget the game. The next one starts without records.
auto clear() -> void;
/// Take the statistics and achievements of a save, after its kills.
auto load(const JsonObject& save) -> void;
/// The rest of the same save. `names` has the file in the save folder that each piece came from, by
/// the name of the member of `pieces`; a damaged one is reported and kept.
auto load_files(const pieces& files, std::map<std::string, std::string> names = {}) -> void;
/// The state for a save, with everything that happened so far.
auto save() -> const pieces&;
/// What the last `save` returned.
auto saved() -> const pieces&;
/// Write the members of a save that `load` reads.
auto write(JsonOut& save) -> void;

/// Add a line to the memorial log that no event stands for. `record_texts.cpp` has the sentences.
auto remember(const std::string& sentence, const std::vector<std::string>& args = {}) -> void;
/// The same with text in the language of the player, for a man and for a woman.
auto remember_text(const std::string& male, const std::string& female) -> void;
/// Send what happened since the last time, and tell the player of new achievements.
auto flush() -> void;

auto diary_input() -> nlohmann::json;
auto export_current_diary() -> void;
auto scores_input() -> nlohmann::json;
auto show_scores() -> void;
auto show_kills(const kill_tracker& kills) -> void;
auto show_diary() -> void;
/// Offer the diary once more after the character's death, and write it to the memorial folder.
auto close_diary() -> void;
/// The text of the memorial file.
auto memorial(const std::string& epitaph) -> std::string;

} // namespace records
