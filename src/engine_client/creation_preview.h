#pragma once

class avatar;

namespace engine_client {
struct component;

namespace world {
/// The character being created has no map square yet.
auto creation_preview(const avatar& you) -> component;
} // namespace world
} // namespace engine_client
