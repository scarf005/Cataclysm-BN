#pragma once

#include <nlohmann/json_fwd.hpp>
#include <string>

namespace world_news
{

/// What the player reads about a damaged save file that exp-server repaired: `file`, `kept`, the
/// names in `lost` and `uncertain`, and whether some are `lost_unnamed`.
auto repair_text( const nlohmann::json &repaired ) -> std::string;

} // namespace world_news
