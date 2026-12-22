#pragma once

#include <nlohmann/json_fwd.hpp>
#include <string>

/// Text of exp-server in the player's language.
///
/// exp-server knows no translation. It names a sentence, a thing of the game's data or a turn, and
/// this makes words of them. `crates/core/src/records/text.rs` has every form that `text` can take.
namespace records {

auto text_of(const nlohmann::json& text) -> std::string;

/// Put words in the place of every object of `value` that has only the member `text`.
auto put_words(nlohmann::json& value) -> void;

} // namespace records
