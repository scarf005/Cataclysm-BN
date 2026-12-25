#pragma once

#include "cata_utility.h"
#include "input.h"
#include "messages.h"
#include "preload_config.h"
#include "replay/replay.h"
#include "rng.h"
#include "utils/path_info.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

/// Makes a world named `w` in a fresh directory in the test user directory. Uses absolute paths, so
/// that a test can change the current directory. On exit, removes the directory, ends the replay,
/// restores what a replay changes (the user paths, the RNG, the compute acceleration and the input
/// timeout) and clears the message log.
struct replay_scope {
    std::filesystem::path root = std::filesystem::absolute(PATH_INFO::user_dir() + "replay_test/");
    std::string savedir = PATH_INFO::savedir();
    std::string config_dir = PATH_INFO::config_dir();
    std::string options = PATH_INFO::options();
    std::string autopickup = PATH_INFO::autopickup();
    std::string memorialdir = PATH_INFO::memorialdir();
    std::string graveyarddir = PATH_INFO::graveyarddir();
    restore_on_out_of_scope<cata_default_random_engine> rng = {rng_get_engine()};
    preload_config::compute_accel accel = preload_config::get_compute_accel();
    int timeout = inp_mngr.get_timeout();
    replay_scope() {
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root / "save" / "w");
        std::ofstream(root / "save" / "w" / "master.gsav") << "{}";
        std::filesystem::create_directories(root / "config");
        PATH_INFO::set_savedir((root / "save").string() + "/");
        PATH_INFO::set_config_dir((root / "config").string() + "/");
    }
    ~replay_scope() {
        replay::stop();
        PATH_INFO::set_savedir(savedir);
        PATH_INFO::set_config_dir(config_dir);
        PATH_INFO::set_options(options);
        PATH_INFO::set_autopickup(autopickup);
        PATH_INFO::set_memorialdir(memorialdir);
        PATH_INFO::set_graveyarddir(graveyarddir);
        preload_config::set_compute_accel(accel);
        inp_mngr.set_timeout(timeout);
        Messages::clear_messages();
        auto error = std::error_code{};
        std::filesystem::remove_all(root, error);
    }
};
