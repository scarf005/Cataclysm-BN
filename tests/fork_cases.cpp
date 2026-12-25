#include "fork_cases.h"

#include <stdexcept>

namespace {
auto ends_with_case = false; ///< Whether this process was forked for one test case.
auto left_state = false;
} // namespace

auto leave_state() -> bool { return left_state = ends_with_case; }

auto state_is_left() -> bool { return left_state; }

#if !defined(_WIN32)

#    include "../src/map/submap_load_manager.h"
#    include "avatar.h"
#    include "debug.h"
#    include "engine_client/calculation.h"
#    include "filesystem.h"
#    include "forked_process.h"
#    include "game.h"
#    include "game/map_constants.h"
#    include "player_helpers.h"
#    include "preload_config.h"
#    include "state_helpers.h"
#    include "utils/path_info.h"
#    include "utils/string_formatter.h"
#    include "world.h"
#    include "worldfactory.h"

#    include <array>
#    include <cerrno>
#    include <csignal>
#    include <cstdio>
#    include <cstdlib>
#    include <exception>
#    include <fcntl.h>
#    include <filesystem>
#    include <iostream>
#    include <poll.h>
#    include <spawn.h>
#    include <sstream>
#    include <sys/resource.h>
#    include <sys/wait.h>
#    include <unistd.h>
#    include <vector>

namespace {
namespace fs = std::filesystem;

/// Both ends close when another program starts.
auto open_pipe() -> std::array<int, 2> {
    auto ends = std::array<int, 2>{};
    if (pipe(ends.data()) != 0) { throw std::runtime_error("no pipe"); }
    for (const auto end : ends) { fcntl(end, F_SETFD, FD_CLOEXEC); }
    return ends;
}

/// An exp-server that calculates for this process alone.
class own_server {
public:
    own_server() {
        const auto* const program = std::getenv("EXP_SERVER");
        if (program == nullptr) { throw std::runtime_error("EXP_SERVER is not set"); }
        const auto input = open_pipe();
        const auto output = open_pipe();
        // exp-server gives its address only to a program that it starts. This one waits for the end
        // of its input, which comes with the end of this process, however that ends.
        // The end of the input makes `read` fail, which is no fault of the server.
        constexpr auto tell =
            "echo \"$EXP_CALC_PORT $EXP_CALC_TOKEN $EXP_CALC_GENERATION\"; read -r end; exit 0";
        const auto arguments = std::array{
            program, "--calculate-for", "/bin/sh", "-c", tell, static_cast<const char*>(nullptr)};
        auto handles = posix_spawn_file_actions_t{};
        posix_spawn_file_actions_init(&handles);
        posix_spawn_file_actions_adddup2(&handles, input[0], STDIN_FILENO);
        posix_spawn_file_actions_adddup2(&handles, output[1], STDOUT_FILENO);
        const auto error = posix_spawn(
            &process, program, &handles, nullptr, const_cast<char* const*>(arguments.data()),
            environ);
        posix_spawn_file_actions_destroy(&handles);
        if (error != 0) { throw std::runtime_error("EXP_SERVER cannot start"); }
        close(input[0]);
        close(output[1]);
        lifeline = input[1];
        auto text = std::string{};
        for (auto letter = char{}; read(output[0], &letter, 1) == 1 && letter != '\n';) {
            text += letter;
        }
        close(output[0]);
        auto address = calculation::server{};
        std::istringstream(text) >> address.port >> address.token >> address.generation;
        if (address.port == 0) { throw std::runtime_error("exp-server did not start"); }
        forked_process::use_server(address);
    }
    own_server(const own_server&) = delete;
    auto operator=(const own_server&) -> own_server& = delete;

    ~own_server() { stop(); }

    /// Closes the world and waits, so that the time of the server counts as that of this process.
    /// Returns the status of the server, which is not 0 if it could not finish the last save.
    auto stop() -> int {
        if (process < 0) { return 0; }
        close(lifeline);
        auto status = 0;
        while (waitpid(process, &status, 0) < 0) {
            if (errno != EINTR) {
                status = -1;
                break;
            }
        }
        process = -1;
        return status;
    }

private:
    pid_t process = -1;
    int lifeline = -1;
};

/// Gives this process its own save folder, threads and character.
auto settle(const std::string& loaded_user_dir, const std::string& user_dir) -> void {
    fs::copy(loaded_user_dir, user_dir, fs::copy_options::recursive);
    PATH_INFO::init_user_dir(user_dir);
    PATH_INFO::set_standard_filenames();
    PATH_INFO::set_config_dir(user_dir + "config/");
    world_generator->active_world->reopen();
    world_generator->active_world->allow_saves();

    forked_process::start_threads();
    forked_process::forget_moods();
    forked_process::forget_records();
    // This opens the session of the moods. A case that answers in the place of exp-server does not
    // expect to be asked for it.
    new_avatar();
    clear_avatar();
    get_avatar().setpos(tripoint_bub_ms(g_half_mapsize * SEEX, g_half_mapsize * SEEY, 0));
    set_state_is_clear(true);
    ends_with_case = true;
}

struct request {
    int number = 0;
    std::string log;
    std::string pattern;
};

struct child {
    int number = 0;
    pid_t process = -1;
    int alive = -1; ///< The other end closes with the process.
};

auto redirect(const std::string& path, const int flags, const std::vector<int>& to) -> void {
    const auto file = open(path.c_str(), flags | O_CLOEXEC, 0644);
    if (file < 0) { _exit(EXIT_FAILURE); }
    for (const auto handle : to) { dup2(file, handle); }
}

} // namespace

auto serve_forked_cases(
    const std::string& user_dir, const std::function<auto(const std::string&)->int>& run) -> int {
    // The runner names the step that hangs.
    cata_printf("fork: loaded\n");
    std::fflush(stdout);
    submap_loader.drain_lazy_loads();
    clear_all_state();
    submap_loader.drain_lazy_loads();

    auto children = std::vector<child>{};
    const auto start = [&](const request& wanted) {
        const auto alive = open_pipe();
        std::cout.flush();
        std::fflush(nullptr);
        const auto process = fork();
        if (process == 0) {
            // The runner ends a case with all its processes.
            setpgid(0, 0);
            redirect("/dev/null", O_RDONLY, {STDIN_FILENO});
            redirect(wanted.log, O_CREAT | O_WRONLY | O_TRUNC, {STDOUT_FILENO, STDERR_FILENO});
            auto code = EXIT_FAILURE;
            try {
                auto server = own_server{};
                settle(user_dir, fs::path(wanted.log).replace_extension("").string() + "/");
                code = run(wanted.pattern);
                if (const auto status = server.stop(); status != 0) {
                    throw std::runtime_error(
                        string_format("exp-server failed after the case (wait status %d)", status));
                }
            } catch (const std::exception& error) {
                cata_print_stderr(string_format("Terminated: %s\n", error.what()));
                code = EXIT_FAILURE;
            }
            std::cout.flush();
            std::fflush(nullptr);
            // The globals belong to the first process.
            _exit(code);
        }
        close(alive[1]);
        if (process < 0) { throw std::runtime_error("no fork"); }
        setpgid(process, process);
        children.push_back({.number = wanted.number, .process = process, .alive = alive[0]});
        cata_printf("fork: started %d %d\n", wanted.number, static_cast<int>(process));
    };
    const auto end = [&](const child& ended) {
        auto status = 0;
        auto used = rusage{};
        wait4(ended.process, &status, 0, &used);
        close(ended.alive);
        const auto seconds =
            used.ru_utime.tv_sec + used.ru_stime.tv_sec
            + (used.ru_utime.tv_usec + used.ru_stime.tv_usec) / 1e6;
        cata_printf("fork: ended %d %d %.3f\n", ended.number, status, seconds);
    };

    cata_printf("fork: ready\n");
    auto input = std::string{};
    while (true) {
        std::fflush(stdout);
        auto waiting = std::vector<pollfd>{{.fd = STDIN_FILENO, .events = POLLIN, .revents = 0}};
        for (const auto& it : children) {
            waiting.push_back({.fd = it.alive, .events = POLLIN, .revents = 0});
        }
        if (poll(waiting.data(), waiting.size(), -1) < 0) {
            if (errno == EINTR) { continue; }
            break;
        }
        for (auto i = children.size(); i-- > 0;) {
            if (waiting[i + 1].revents == 0) { continue; }
            end(children[i]);
            children.erase(children.begin() + i);
        }
        if (waiting[0].revents == 0) { continue; }
        auto buffer = std::array<char, 4096>{};
        const auto size = read(STDIN_FILENO, buffer.data(), buffer.size());
        if (size <= 0) { break; }
        input.append(buffer.data(), size);
        for (auto line_end = input.find('\n'); line_end != std::string::npos;
             line_end = input.find('\n')) {
            auto line = std::istringstream(input.substr(0, line_end));
            input.erase(0, line_end + 1);
            auto wanted = request{};
            line >> wanted.number >> std::ws;
            std::getline(line, wanted.log, '\t');
            std::getline(line, wanted.pattern);
            start(wanted);
        }
    }
    for (const auto& it : children) { kill(-it.process, SIGKILL); }
    return EXIT_SUCCESS;
}

auto passes_in_own_process(const std::function<auto()->void>& body) -> bool {
    submap_loader.drain_lazy_loads();
    clear_all_state();
    submap_loader.drain_lazy_loads();
    const auto loaded = PATH_INFO::user_dir();
    // Beside the folder, which cannot be copied into itself.
    const auto own = fs::path(loaded).parent_path().string() + "_own_" + get_pid_string() + "/";
    std::cout.flush();
    std::fflush(nullptr);
    const auto process = fork();
    if (process == 0) {
        auto passed = false;
        try {
            // A compute device waits for its threads, which stay in the first process. Loading the
            // options sets the device again, but not over this.
            preload_config::override_compute_accel(preload_config::compute_accel::cpu);
            auto server = own_server{};
            settle(loaded, own);
            const auto failed = failed_assertions();
            const auto had_error = debug_has_error_been_observed();
            body();
            passed = failed_assertions() == failed && debug_has_error_been_observed() == had_error
                  && server.stop() == 0;
        } catch (const std::exception& error) {
            cata_print_stderr(string_format("Terminated: %s\n", error.what()));
        } catch (...) {
            // A REQUIRE that failed has said so.
        }
        std::cout.flush();
        std::fflush(nullptr);
        // The globals belong to the first process.
        _exit(passed ? EXIT_SUCCESS : EXIT_FAILURE);
    }
    if (process < 0) { throw std::runtime_error("no fork"); }
    auto status = 0;
    while (waitpid(process, &status, 0) < 0) {
        if (errno != EINTR) { throw std::runtime_error("the process is lost"); }
    }
    if (status == 0) { fs::remove_all(own); }
    return status == 0;
}

#else

auto passes_in_own_process(const std::function<auto()->void>& /*body*/) -> bool {
    throw std::runtime_error("This needs fork().");
}

#endif
