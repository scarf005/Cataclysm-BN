#include "catch/catch.hpp"
#include "loading_ui.h"
#include "mod_manager.h"
#include "options.h"
#include "type_id.h"

TEST_CASE("loading_screen_images_option_exists", "[loading_ui]") {
    REQUIRE(get_options().has_option("LOADING_SCREEN_IMAGES"));
    CHECK(get_options().get_option("LOADING_SCREEN_IMAGES").getValue() == "true");
}

TEST_CASE("mod_loading_images_default_to_loading_directory", "[loading_ui]") {
    CHECK(mod_id("bn")->loading_images == std::set<std::string>{"loading/"});
}
