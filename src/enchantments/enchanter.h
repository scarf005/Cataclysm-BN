#include "item.h"
#include "map/mapdata.h"
#include "requirements.h"

#include <vector>

namespace enchanter {

auto total_requirements(const enchant_info& info) -> requirement_data;

struct enchant_options {
    item& target;
    furn_str_id furniture;
    /// Id of the offer in the `enchanter` list of the furniture.
    std::string enchanter_id;
};
/// Applies an offer and uses up its components. Returns false if they are not at hand.
auto enchant_item(Character& who, const enchant_options& opts) -> bool;

auto enchantment_info(const enchant_info& info, Character& crafter, int fold_width, item& itm)
    -> std::vector<std::string>;

} // namespace enchanter
