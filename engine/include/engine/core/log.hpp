// Structured log: one JSON object per line, to stderr or to a size-capped,
// rotating file. Never unbounded — an unrotated daemon log that eats the disk
// is a bug this design exists to rule out. Total disk use is at most
// `max_file_bytes * (keep_rotated + 1)`: a record longer than the cap is cut on
// a character boundary to fit, and marked `"truncated":true`. Text that is not
// UTF-8 is logged with U+FFFD in its place, so every line is strict JSON.
//
// Line shape:
// {"ts":"2026-12-07T10:00:00.000Z","level":"info","at":"engine/src/x.cpp:12","req":"42","msg":"..."}
// `req` is omitted when the line belongs to no request. `at` is the call in this
// codebase: what a bug report shows of a line, whose message can name the user's
// files (docs/engine/crash-reports.md).
#ifndef ULSP_ENGINE_CORE_LOG_HPP
#define ULSP_ENGINE_CORE_LOG_HPP

#include "engine/core/clock.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <source_location>
#include <string>
#include <string_view>

namespace ulsp::core {

enum class LogLevel : std::uint8_t { trace, debug, info, warn, error };

std::string_view to_string(LogLevel level) noexcept;

/// The smallest size cap: room for one record's fixed fields (`at` cut to
/// `max_logged_place_bytes`), a request id cut to `max_logged_request_id_bytes`,
/// and some message.
inline constexpr std::uint64_t min_log_file_bytes = 1024;
inline constexpr std::size_t max_logged_request_id_bytes = 256;
/// The source file of a record's `at`, escaped: a path `source_file` accepts is shorter.
inline constexpr std::size_t max_logged_place_bytes = 256;

struct LogConfig {
    /// Empty: write to stderr (rotation does not apply).
    std::filesystem::path file;
    /// At least `min_log_file_bytes`.
    std::uint64_t max_file_bytes = std::uint64_t{8} << 20;
    /// Rotated files kept beside the live one: `<file>.1` (newest) .. `<file>.N`.
    unsigned keep_rotated = 3;
    LogLevel min_level = LogLevel::info;
};

class Logger {
public:
    /// Throws `ConfigError` for a cap below `min_log_file_bytes`, `IoError`
    /// when the file's directory does not exist.
    Logger(LogConfig config, const Clock& clock);

    bool enabled(LogLevel level) const noexcept { return level >= config_.min_level; }

    /// Whoever logs goes on whatever becomes of the record: a full disk costs log lines
    /// and nothing else. One that cannot be written goes to stderr and is counted; the
    /// next opens the file again, and the first that fits follows one that says how many
    /// are missing.
    void log(LogLevel level, std::string_view message, std::string_view request_id = {},
             std::source_location at = std::source_location::current()) noexcept;

    /// How many records the file did not take so far (`ulsp daemon status`).
    std::uint64_t lost() const noexcept { return lost_.load(); }

private:
    std::string format(LogLevel level, std::string_view message, std::string_view request_id,
                       const std::source_location& at) const;
    // Each: whether the file took it.
    bool open_file();
    bool rotate();
    bool append(const std::string& line);
    bool write(const std::string& line);

    LogConfig config_;
    const Clock& clock_;
    std::mutex mutex_;
    std::ofstream out_; // closed: the last record did not get in
    std::uint64_t written_ = 0;
    std::atomic<std::uint64_t> lost_{0};
    std::uint64_t told_ = 0; // of the lost ones, how many the file says are missing
};

/// Appends `text` as a JSON string body (no quotes): escapes `"`, `\` and
/// control characters, and writes each malformed UTF-8 subpart as `�`.
/// Appends at most `max_bytes`, stopping on a character boundary; returns
/// false when it stopped early. Exposed for the test of the escaping rule.
bool append_json_escaped(std::string& out, std::string_view text,
                         std::size_t max_bytes = std::string::npos);

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_LOG_HPP
