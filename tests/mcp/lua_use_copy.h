#pragma once

#include <memory>
#include <string>

class iuse_actor;

namespace lua_use_test {
/// The only action of a test item, with the options that it got from JSON.
auto only_use(const std::string& id) -> const iuse_actor&;

/// Load a copy of an item use as a mod would, without changing any item type.
auto load_copy(const std::string& id, const std::string& name, const std::string& json)
    -> std::unique_ptr<iuse_actor>;
} // namespace lua_use_test
