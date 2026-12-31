// What a call that was killed leaves behind: a staging directory by its name, and all there are.
#ifndef ULSP_TESTS_ENGINE_EDIT_STOPPED_CALLS_HPP
#define ULSP_TESTS_ENGINE_EDIT_STOPPED_CALLS_HPP

#include "engine/core/hash.hpp"

#include <cstdint>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {

/// No system gives out so high a number.
inline constexpr long nobody = 2147483646;

/// The directory in which a file called `file` is staged, as the writer names it
/// (engine/src/edit/staging_record.hpp) where the system does not say when a process was started:
/// 'w' written, 'n' new.
inline std::string staging_name(char what, std::string_view before, std::string_view after,
                                std::string_view file, long process = nobody) {
    return std::format(".ulsp-tmp-{}{:016x}-{:016x}-{:08x}-p{}-1", what, core::hash64(before),
                       core::hash64(after),
                       static_cast<std::uint32_t>(core::hash64(file) & 0xffffffffU), process);
}

/// That of an old file called `file` that is out of its place, for the new one at `way` from its
/// directory: `../lib/util.ts`.
inline std::string aside_name(std::string_view before, std::string_view after,
                              std::string_view file, std::string_view way) {
    auto name = staging_name('o', before, after, file);
    name.insert(name.rfind("-p") + 1, std::format("{:08x}-", static_cast<std::uint32_t>(
                                                                 core::hash64(way) & 0xffffffffU)));
    return name;
}

/// What a text is called in one while it is written (engine/src/edit/staged_swap.hpp).
#if defined(_WIN32)
inline constexpr const char* unfinished_name = "tmp";
#else
inline constexpr const char* unfinished_name = ".ulsp-tmp-unfinished";
#endif

/// Each staging directory below `root`.
inline std::vector<std::filesystem::path> stagings_below(const std::filesystem::path& root) {
    std::vector<std::filesystem::path> out;
    for (const auto& each : std::filesystem::recursive_directory_iterator(root)) {
        if (each.path().filename().string().starts_with(".ulsp-tmp-")) {
            out.push_back(each.path());
        }
    }
    return out;
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_EDIT_STOPPED_CALLS_HPP
