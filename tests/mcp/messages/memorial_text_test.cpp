#include "catch/catch.hpp"
#include "event/records.h"
#include "messages.h"
#include "state_helpers.h"

#include <string>

/// The place and the messages came with their color tags, and an empty hand with a NUL.
TEST_CASE("the memorial file is plain text", "[memorial]") {
    clear_all_state();
    Messages::clear_messages();
    add_msg("A <color_c_light_green>green</color> message.");

    const auto text = records::memorial("last words");

    CHECK(text.find("A green message.") != std::string::npos);
    CHECK(text.find("<color") == std::string::npos);
    CHECK(text.find("</color>") == std::string::npos);
    CHECK(text.find('\0') == std::string::npos);
}
