#include "save_progress.h"

#include "game.h"

namespace save_progress {
namespace {
/// Whether something `game::get_moves_since_last_save` does not count changed.
auto changed = false;
} // namespace

auto mark_saved() -> void { changed = false; }

auto mark_changed() -> void { changed = true; }

auto unsaved() -> bool { return changed || g->get_moves_since_last_save() > 0; }

} // namespace save_progress
