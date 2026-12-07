// Structured log: one JSON object per line, to stderr or to a size-capped,
// rotating file. Never unbounded — an unrotated daemon log that eats the disk
// is a bug this design exists to rule out. Total disk use is at most
// `max_file_bytes * (keep_rotated + 1)`, plus one line.
//
// Line shape: {"ts":"2026-12-07T10:00:00.000Z","level":"info","req":"42","msg":"..."}
// `req` is omitted when the line belongs to no request.
#ifndef ULSP_ENGINE_CORE_LOG_HPP
#define ULSP_ENGINE_CORE_LOG_HPP

#include "engine/core/clock.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>

namespace ulsp::core {

enum class LogLevel : std::uint8_t { trace, debug, info, warn, error };

std::string_view to_string(LogLevel level) noexcept;

struct LogConfig {
    /// Empty: write to stderr (rotation does not apply).
    std::filesystem::path file;
    std::uint64_t max_file_bytes = std::uint64_t{8} << 20;
    /// Rotated files kept beside the live one: `<file>.1` (newest) .. `<file>.N`.
    unsigned keep_rotated = 3;
    LogLevel min_level = LogLevel::info;
};

class Logger {
public:
    /// Throws `ConfigError` for a zero size cap, `IoError` when the file cannot be opened.
    Logger(LogConfig config, const Clock& clock);

    bool enabled(LogLevel level) const noexcept { return level >= config_.min_level; }

    void log(LogLevel level, std::string_view message, std::string_view request_id = {});

private:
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
/// control characters. Exposed for the test of the escaping rule.
void append_json_escaped(std::string& out, std::string_view text);

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_LOG_HPP
