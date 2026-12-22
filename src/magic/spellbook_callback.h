#pragma once

#include "magic/magic.h"
#include "type_id.h"
#include "ui.h"

#include <vector>

class spellbook_callback: public uilist_callback {
private:
    std::vector<spell_type> spells;

public:
    void add_spell(const spell_id& sp);
    void refresh(uilist* menu) override;
    auto row_details(const uilist& menu, int entry_index) const -> uilist_row_details override;
};
