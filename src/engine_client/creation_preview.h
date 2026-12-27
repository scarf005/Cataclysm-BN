#pragma once

class avatar;
class profession;

namespace engine_client {
struct component;

namespace world {
/// The character being created has no map square yet. It is drawn with the gear and bionics of
/// `job`, which the character only gets when creation ends.
auto creation_preview(const avatar& you, const profession& job) -> component;
} // namespace world
} // namespace engine_client
