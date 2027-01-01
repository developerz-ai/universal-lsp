// What a call that was killed leaves behind: a staging directory by its name, and all there are.
#ifndef ULSP_TESTS_ENGINE_EDIT_STOPPED_CALLS_HPP
#define ULSP_TESTS_ENGINE_EDIT_STOPPED_CALLS_HPP

#include "edit/staged_file_posix.hpp"
#include "edit/staged_file_win.hpp"
#include "edit/staging_record.hpp"
#include "engine/core/hash.hpp"

#include <cstdint>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace ulsp::test {

/// No system gives out so high a number.
inline constexpr long nobody = 2147483646;

/// Eight digits of the hash of `text`.
inline std::string short_hash(std::string_view text) {
    return std::format("{:08x}", static_cast<std::uint32_t>(core::hash64(text) & 0xffffffffU));
}

/// As a record has the PID namespace of this process, with its dash; empty: the system has none.
inline std::string own_space() {
    std::error_code none; // not on Linux
    const auto space = std::filesystem::read_symlink("/proc/self/ns/pid", none).string();
    return space.empty() ? space : short_hash(space) + "-";
}

/// The directory in which a file called `file` is staged, as the writer names it
/// (engine/src/edit/staging_record.hpp) where the system does not say when a process was started:
/// 'w' written. The two below are of a move.
inline std::string staging_name(char what, std::string_view before, std::string_view after,
                                std::string_view file, long process = nobody,
                                const std::string& space = own_space()) {
    return std::format(".ulsp-tmp-{}{:016x}-{:016x}-{}-p{}-{}1", what, core::hash64(before),
                       core::hash64(after), short_hash(file), process, space);
}

/// `name` with the way from its directory to the other file of the move: `../lib/util.ts`.
inline std::string with_way(std::string name, std::string_view way) {
    name.insert(name.rfind("-p") + 1, short_hash(way) + "-");
    return name;
}

/// That of an old file called `file` that is out of its place, for the new one at `way`, which is
/// the file `now` as it is there at this moment.
inline std::string aside_name(std::string_view before, std::string_view after,
                              std::string_view file, std::string_view way,
                              const std::filesystem::path& now,
                              const std::string& space = own_space()) {
    auto name = with_way(staging_name('o', before, after, file, nobody, space), way);
    name.insert(name.rfind("-p") + 1, edit::detail::which_file(edit::detail::held_at(now)) + "-");
    return name;
}

/// That of a new file called `file`, made of the old one at `way`; empty once it is in its place.
inline std::string new_name(std::string_view before, std::string_view after, std::string_view file,
                            std::string_view way) {
    return with_way(staging_name('n', before, after, file), way);
}

/// What a text is called in one while it is written (engine/src/edit/staged_swap.hpp).
#if defined(_WIN32)
inline constexpr const char* unfinished_name = "tmp";
#else
inline constexpr const char* unfinished_name = ".ulsp-tmp-unfinished";
#endif

/// Each staging directory below `root`, and a text in one that is called as they are
/// (swap_by_link).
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
