#pragma once

/// The format version of the data that this thread reads: `savegame_loading_version`, unless the
/// thread reads a file that has a version of its own, such as an overmap.
auto loading_save_version() -> int;

/// While it lives, this thread reads data of the version. Workers load overmaps, so the version of
/// their files must not reach the data that other threads read.
class scoped_save_version {
public:
    explicit scoped_save_version(int version);
    scoped_save_version(const scoped_save_version&) = delete;
    auto operator=(const scoped_save_version&) -> scoped_save_version& = delete;
    ~scoped_save_version();

private:
    int previous_;
};
