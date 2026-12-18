// The crash files on disk: listing, reading back, bounding, and saying once that
// a new one is there.
#ifndef ULSP_ENGINE_CRASH_FILES_HPP
#define ULSP_ENGINE_CRASH_FILES_HPP

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::crash {

inline constexpr std::size_t max_crash_files = 10;

/// Where crash files go, under the private state directory (cache::cache_base).
std::filesystem::path crash_dir(const std::filesystem::path& state_dir);

/// One crash file, read back. A line survives only when its value has the shape a
/// handler writes for its key (crash/fields.hpp); `message`, free text, never does.
/// That is a check of shape, not of provenance: anybody who can write the file can
/// write a value of the right shape, so a field is "a number, a known word, a place
/// in our source", never "written by ulsp".
struct CrashFile {
    std::string name;
    std::vector<std::pair<std::string, std::string>> fields;
    /// "0x1a2b" (an address in the executable) or "outside"; innermost first.
    std::vector<std::string> frames;

    /// "" when the file has no such field.
    std::string_view field(std::string_view key) const noexcept;
};

CrashFile parse_crash_file(std::string name, std::string_view text);

/// The crash files in `dir`, newest first; none when the directory does not exist.
std::vector<CrashFile> read_crash_files(const std::filesystem::path& dir);

/// Deletes the oldest files past `max_crash_files`.
void prune_crash_files(const std::filesystem::path& dir) noexcept;

/// One line naming the newest crash, the first time it is asked for after that
/// crash; nullopt otherwise. Never throws: a note must not fail the command.
std::optional<std::string> new_crash_notice(const std::filesystem::path& dir) noexcept;

} // namespace ulsp::crash

#endif // ULSP_ENGINE_CRASH_FILES_HPP
