#include "engine/core/move_file.hpp"

#if defined(_WIN32)
#include <chrono>
#include <thread>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ulsp::core {

std::error_code when_free(const std::function<std::error_code()>& attempt,
                          [[maybe_unused]] const std::function<void()>& blocked) {
    std::error_code refused = attempt();
#if defined(_WIN32)
    const auto in_use = [&] {
        return refused.value() == ERROR_ACCESS_DENIED || refused.value() == ERROR_SHARING_VIOLATION;
    };
    for (auto wait = std::chrono::milliseconds{1}; in_use() && wait.count() <= 512; wait *= 2) {
        if (blocked) {
            blocked();
        }
        std::this_thread::sleep_for(wait);
        refused = attempt();
    }
#endif
    return refused;
}

std::error_code move_file(const std::filesystem::path& from, const std::filesystem::path& to,
                          const std::function<void()>& blocked) {
    return when_free(
        [&] {
            std::error_code refused;
            std::filesystem::rename(from, to, refused);
            return refused;
        },
        blocked);
}

} // namespace ulsp::core
