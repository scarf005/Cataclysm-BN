#include "catch/catch.hpp"
#include "filesystem.h"
#include "preload_config.h"
#include "utils/path_info.h"

#include <fstream>
#include <iterator>
#include <string>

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
