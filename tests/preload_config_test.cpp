#include "cata_utility.h"
#include "catch/catch.hpp"
#include "filesystem.h"
#include "preload_config.h"
#include "utils/path_info.h"

#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>

namespace {

class preload_config_file_guard {
public:
    ~preload_config_file_guard() {
        remove_file(PATH_INFO::preload());
        preload_config::set_compute_accel(preload_config::compute_accel::auto_select);
    }
};

auto read_preload_config() -> std::string {
    REQUIRE(assure_dir_exist(PATH_INFO::config_dir()));
    auto file = std::ifstream(PATH_INFO::preload(), std::ios::binary);
    REQUIRE(file.good());
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

auto write_preload_config(const std::string& contents) -> void {
    REQUIRE(assure_dir_exist(PATH_INFO::config_dir()));
    auto file = std::ofstream(PATH_INFO::preload(), std::ios::binary);
    REQUIRE(file.good());
    file << contents;
}

} // namespace

/// Old preload files hold settings of the removed tiles frontend. Loading one must still work.
TEST_CASE("preload config ignores settings it does not read", "[preload_config]") {
    auto restore_preload_config = preload_config_file_guard();
    write_preload_config(R"({ "compute_acceleration": "cpu", "texture_streaming": 0 })");

    preload_config::load();

    CHECK(preload_config::get_compute_accel() == preload_config::compute_accel::cpu);
}

/// Saving the options wrote the backend of one start into the profile, and every later start used
/// it. A start with a backend that the machine lacks broke the ones after it.
TEST_CASE("the graphics backend of the command line is for one start", "[preload_config]") {
    const auto restore_preload_config = preload_config_file_guard();
    // A test run can itself have a backend from its command line.
    const auto given = std::string(preload_config::get_gpu_backend_override());
    const auto restore_override = on_out_of_scope([&] {
        write_preload_config("{}");
        preload_config::load();
        preload_config::set_gpu_backend_override(
            given.empty() ? std::nullopt : std::optional<std::string_view>(given));
    });
    preload_config::set_gpu_backend_override(std::nullopt);
    write_preload_config(R"({ "gpu_backend": "vulkan" })");
    // The command line is read before the profile.
    preload_config::set_gpu_backend_override("direct3d12");
    preload_config::load();
    CHECK(preload_config::get_gpu_backend_override() == "direct3d12");

    preload_config::save();

    CHECK(read_preload_config().contains("vulkan"));
    CHECK_FALSE(read_preload_config().contains("direct3d12"));
    preload_config::set_gpu_backend_override(std::nullopt);
    CHECK(preload_config::get_gpu_backend_override() == "vulkan");
}

TEST_CASE("preload config accepts explicit compute acceleration backends", "[preload_config]") {
    CHECK(preload_config::compute_accel_from_string("auto")
          == preload_config::compute_accel::auto_select);
    CHECK(preload_config::compute_accel_from_string("cpu") == preload_config::compute_accel::cpu);
    CHECK(preload_config::compute_accel_from_string("gpu") == preload_config::compute_accel::gpu);
    CHECK(preload_config::compute_accel_from_string("gpu_software")
          == preload_config::compute_accel::gpu_software);

    CHECK(preload_config::compute_accel_from_string("off") == preload_config::compute_accel::cpu);
    CHECK(preload_config::compute_accel_from_string("force") == preload_config::compute_accel::gpu);
    CHECK(preload_config::compute_accel_from_string("software")
          == preload_config::compute_accel::gpu_software);

    CHECK(preload_config::compute_accel_to_string(preload_config::compute_accel::auto_select)
          == "auto");
    CHECK(preload_config::compute_accel_to_string(preload_config::compute_accel::cpu) == "cpu");
    CHECK(preload_config::compute_accel_to_string(preload_config::compute_accel::gpu) == "gpu");
    CHECK(preload_config::compute_accel_to_string(preload_config::compute_accel::gpu_software)
          == "gpu_software");
}
