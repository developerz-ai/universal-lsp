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
    /// when the file cannot be opened.
    Logger(LogConfig config, const Clock& clock);

    bool enabled(LogLevel level) const noexcept { return level >= config_.min_level; }

    /// Throws `IoError` when the record cannot be written or rotation fails:
    /// a log that silently stops logging is worse than a loud one.
    void log(LogLevel level, std::string_view message, std::string_view request_id = {},
             std::source_location at = std::source_location::current());

private:
    std::string format(LogLevel level, std::string_view message, std::string_view request_id,
                       const std::source_location& at) const;
    void open_file();
    void rotate();
    void write_line(const std::string& line);

    LogConfig config_;
    const Clock& clock_;
    std::mutex mutex_;
    std::ofstream out_;
    std::uint64_t written_ = 0;
};

/// Appends `text` as a JSON string body (no quotes): escapes `"`, `\` and
/// control characters, and writes each malformed UTF-8 subpart as `�`.
/// Appends at most `max_bytes`, stopping on a character boundary; returns
/// false when it stopped early. Exposed for the test of the escaping rule.
bool append_json_escaped(std::string& out, std::string_view text,
                         std::size_t max_bytes = std::string::npos);

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_LOG_HPP
