#pragma once

#include <cstddef>
#include <istream>
#include <streambuf>
#include <string>
#include <utility>

/// Read-only stream buffer over an owned string.
class memory_streambuf: public std::streambuf {
public:
    explicit memory_streambuf(std::string contents): data_(std::move(contents)) {
        setg(data_.data(), data_.data(), data_.data() + data_.size());
    }
    memory_streambuf(const memory_streambuf&) = delete;
    auto operator=(const memory_streambuf&) -> memory_streambuf& = delete;

protected:
    auto seekoff(
        const off_type off, const std::ios_base::seekdir dir, const std::ios_base::openmode which)
        -> pos_type override {
        if (!(which & std::ios_base::in)) { return pos_type(off_type(-1)); }
        const auto base = [&]() -> off_type {
            switch (dir) {
                case std::ios_base::beg:
                    return 0;
                case std::ios_base::cur:
                    return gptr() - eback();
                case std::ios_base::end:
                    return egptr() - eback();
                default:
                    return -1;
            }
        }();
        const auto target = base + off;
        if (base < 0 || target < 0 || target > egptr() - eback()) { return pos_type(off_type(-1)); }
        setg(eback(), eback() + target, egptr());
        return pos_type(target);
    }
    auto seekpos(const pos_type pos, const std::ios_base::openmode which) -> pos_type override {
        return seekoff(off_type(pos), std::ios_base::beg, which);
    }

private:
    std::string data_;
};

/// Input stream reading from an owned string through memory_streambuf.
class memory_istream: public std::istream {
public:
    explicit memory_istream(std::string contents)
        : std::istream(nullptr),
          buffer_(std::move(contents)) {
        rdbuf(&buffer_);
    }

private:
    memory_streambuf buffer_;
};
