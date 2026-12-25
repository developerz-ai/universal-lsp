// Files saved a moment ago, without waiting for the moments to pass: a clock the test sets,
// and a save that leaves the size and the mtime as they were.
#ifndef ULSP_TESTS_ENGINE_WORKSPACE_SAVED_FILES_HPP
#define ULSP_TESTS_ENGINE_WORKSPACE_SAVED_FILES_HPP

#include "engine/core/clock.hpp"
#include "workspace/dir_reader.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

namespace ulsp::test {

/// Starts at the time of day, which is what the files a test writes get, and then stands still.
class WallClock final : public core::Clock {
public:
    std::chrono::steady_clock::time_point now() const noexcept override {
        return std::chrono::steady_clock::time_point{
            std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                std::chrono::nanoseconds{steady_ns_.load()})};
    }

    std::chrono::system_clock::time_point wall_now() const noexcept override {
        return std::chrono::system_clock::time_point{
            std::chrono::duration_cast<std::chrono::system_clock::duration>(
                std::chrono::nanoseconds{wall_ns_.load()})};
    }

    void pass(std::chrono::nanoseconds time) noexcept {
        steady_ns_ += time.count();
        wall_ns_ += time.count();
    }

    void set_back(std::chrono::nanoseconds by) noexcept { wall_ns_ -= by.count(); }

private:
    std::atomic<std::int64_t> steady_ns_{0};
    std::atomic<std::int64_t> wall_ns_{std::chrono::duration_cast<std::chrono::nanoseconds>(
                                           std::chrono::system_clock::now().time_since_epoch())
                                           .count()};
};

/// Does `change` to `file` until its change time is another one, which the real window makes sure
/// of and the test's clock does not. Fails where no change ever shows there.
template <class Change>
void in_another_moment(const std::filesystem::path& file, const Change& change) {
    const auto changed = [&] {
        return workspace::detail::stat_path(file).value().value().stat.change_ns;
    };
    const auto before = changed();
    for (int tries = 0; tries < 100'000; ++tries) { // a system's clock ticks every few hundred
        change();
        if (changed() != before) {
            return;
        }
    }
    ADD_FAILURE() << file << " has the same change time after 100,000 changes";
}

/// Writes `text`, as long as what is there, and puts the mtime back: `touch -r`.
inline void save_unseen(const std::filesystem::path& file, const std::string& text) {
    const auto written = std::filesystem::last_write_time(file);
    in_another_moment(file, [&] {
        std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
        std::filesystem::last_write_time(file, written);
    });
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_WORKSPACE_SAVED_FILES_HPP
