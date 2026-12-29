// The one way a test writes a file it may write over: a stream that could not open it says nothing,
// and the test goes on with what was there.
#ifndef ULSP_TESTS_ENGINE_CORE_SPIT_HPP
#define ULSP_TESTS_ENGINE_CORE_SPIT_HPP

#include "engine/core/error.hpp"
#include "engine/core/move_file.hpp"

#include <cerrno>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string_view>
#include <system_error>

namespace ulsp::test {

/// `file` holds `text`, or why it does not. On Windows somebody else may have it open for a moment
/// (core::when_free, which calls `blocked`).
[[nodiscard]] inline std::error_code written(const std::filesystem::path& file,
                                             std::string_view text,
                                             const std::function<void()>& blocked = {}) {
    return core::when_free(
        [&]() -> std::error_code {
            errno = 0;
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out << text;
            out.close();
            if (out) {
                return {};
            }
            const int refused = errno;
#if defined(_WIN32)
            if (refused == EACCES) { // the C runtime's word for either that when_free waits out
                constexpr int access_denied = 5;
                return {access_denied, std::system_category()};
            }
#endif
            return {refused == 0 ? EIO : refused, std::generic_category()};
        },
        blocked);
}

/// `file` holds `text`, in a directory that is made for it. Throws where it cannot be written.
inline void spit(const std::filesystem::path& file, std::string_view text) {
    std::filesystem::create_directories(file.parent_path());
    if (const auto refused = written(file, text)) {
        throw core::IoError("test::spit",
                            "'" + file.string() + "' was not written: " + refused.message(),
                            "see who has it open");
    }
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_CORE_SPIT_HPP
