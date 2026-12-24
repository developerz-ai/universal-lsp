#include "engine/core/log.hpp"

#include "engine/core/error.hpp"
#include "engine/core/utf8.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <exception>
#include <format>
#include <limits>
#include <system_error>

namespace ulsp::core {

std::string_view to_string(LogLevel level) noexcept {
    switch (level) {
    case LogLevel::trace:
        return "trace";
    case LogLevel::debug:
        return "debug";
    case LogLevel::info:
        return "info";
    case LogLevel::warn:
        return "warn";
    case LogLevel::error:
        return "error";
    }
    return "unknown";
}

namespace {

/// The JSON spelling of one ASCII byte; `scratch` backs a `\u00XX` escape.
std::string_view escape_ascii(char c, std::array<char, 6>& scratch) noexcept {
    switch (c) {
    case '"':
        return "\\\"";
    case '\\':
        return "\\\\";
    case '\n':
        return "\\n";
    case '\r':
        return "\\r";
    case '\t':
        return "\\t";
    default:
        break;
    }
    const auto byte = static_cast<unsigned char>(c);
    if (byte >= 0x20) {
        scratch[0] = c;
        return {scratch.data(), 1};
    }
    constexpr std::string_view hex = "0123456789abcdef";
    scratch = {'\\', 'u', '0', '0', hex[byte >> 4U], hex[byte & 0xFU]};
    return {scratch.data(), scratch.size()};
}

/// Whether `file` ends inside a line: a process that died in a write, or a disk that was
/// full, left the start of a record.
bool cut_short(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    return in.tellg() > 0 && in.seekg(-1, std::ios::end) && in.get() != '\n';
}

} // namespace

bool append_json_escaped(std::string& out, std::string_view text, std::size_t max_bytes) {
    std::size_t appended = 0;
    std::array<char, 6> scratch{};
    for (std::size_t i = 0; i < text.size();) {
        const utf8::Sequence seq = utf8::decode(text, i);
        std::string_view piece;
        if (!seq.valid) {
            piece = "\\ufffd";
        } else if (seq.bytes == 1) {
            piece = escape_ascii(text[i], scratch);
        } else {
            piece = text.substr(i, seq.bytes);
        }
        if (piece.size() > max_bytes - appended) {
            return false;
        }
        out += piece;
        appended += piece.size();
        i += seq.bytes;
    }
    return true;
}

Logger::Logger(LogConfig config, const Clock& clock) : config_(std::move(config)), clock_(clock) {
    if (config_.max_file_bytes < min_log_file_bytes) {
        throw ConfigError("core::Logger",
                          "log max_file_bytes is " + std::to_string(config_.max_file_bytes) +
                              " for '" + config_.file.string() + "'",
                          "set a cap of at least " + std::to_string(min_log_file_bytes) +
                              " bytes; an uncapped log is not an option");
    }
    std::error_code ec;
    if (!config_.file.empty() && !open_file() &&
        !std::filesystem::is_directory(config_.file.parent_path(), ec)) {
        throw IoError("core::Logger", "cannot open log file " + config_.file.string(),
                      "check the cache directory exists and is writable");
    }
}

bool Logger::open_file() {
    out_.open(config_.file, std::ios::out | std::ios::app | std::ios::binary);
    if (!out_.is_open()) {
        return false;
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(config_.file, ec);
    written_ = ec ? 0 : size;
    if (cut_short(config_.file)) {
        out_.put('\n');
        ++written_;
    }
    return true;
}

/// False when a file cannot be moved or removed: nothing is written then, or the log
/// would grow past the cap forever.
bool Logger::rotate() {
    out_.close();
    std::error_code ec;
    const auto numbered = [&](unsigned n) {
        auto path = config_.file;
        path += "." + std::to_string(n);
        return path;
    };
    const auto move = [&](const std::filesystem::path& from, const std::filesystem::path& to) {
        if (!ec && std::filesystem::exists(from, ec)) {
            std::filesystem::rename(from, to, ec);
        }
    };
    if (config_.keep_rotated == 0) {
        std::filesystem::remove(config_.file, ec);
    } else {
        std::filesystem::remove(numbered(config_.keep_rotated), ec);
        for (unsigned n = config_.keep_rotated - 1; n >= 1; --n) {
            move(numbered(n), numbered(n + 1));
        }
        move(config_.file, numbered(1));
    }
    return !ec && open_file();
}

bool Logger::append(const std::string& line) {
    if (written_ > 0 && written_ + line.size() > config_.max_file_bytes && !rotate()) {
        return false;
    }
    out_.write(line.data(), static_cast<std::streamsize>(line.size()));
    out_.flush();
    if (!out_) {
        out_.close(); // a stream that failed once takes nothing any more
        return false;
    }
    written_ += line.size();
    return true;
}

bool Logger::write(const std::string& line) {
    if (config_.file.empty()) {
        std::fwrite(line.data(), 1, line.size(), stderr);
        return true;
    }
    if (!out_.is_open() && !open_file()) {
        return false;
    }
    if (const auto lost = lost_.load(); lost != told_) {
        const std::string missing = std::to_string(lost - told_) +
                                    " log records are missing here: the file could not be written";
        if (!append(format(LogLevel::warn, missing, {}, std::source_location::current()))) {
            return false;
        }
        told_ = lost;
    }
    return append(line);
}

std::string Logger::format(LogLevel level, std::string_view message, std::string_view request_id,
                           const std::source_location& at) const {
    constexpr std::string_view end = "\"}\n";
    constexpr std::string_view truncated_end = "\",\"truncated\":true}\n";
    const auto ts = std::chrono::floor<std::chrono::milliseconds>(clock_.wall_now());
    std::string line =
        std::format(R"({{"ts":"{:%FT%T}Z","level":"{}","at":")", ts, to_string(level));
    // source_file admits no character JSON escapes; escaped and bounded all the same,
    // so the record stays valid and its fixed part fits min_log_file_bytes.
    bool complete = append_json_escaped(line, source_file(at), max_logged_place_bytes);
    line += std::format(R"(:{}")", at.line());
    if (!request_id.empty()) {
        line += R"(,"req":")";
        complete = append_json_escaped(line, request_id, max_logged_request_id_bytes);
        line += '"';
    }
    line += R"(,"msg":")";
    // The constructor's minimum cap guarantees the fixed part fits.
    const auto cap = static_cast<std::size_t>(
        std::min<std::uint64_t>(config_.max_file_bytes, std::numeric_limits<std::size_t>::max()));
    const std::size_t budget = cap - line.size() - truncated_end.size();
    complete = append_json_escaped(line, message, budget) && complete;
    line += complete ? end : truncated_end;
    return line;
}

void Logger::log(LogLevel level, std::string_view message, std::string_view request_id,
                 std::source_location at) noexcept {
    if (!enabled(level)) {
        return;
    }
    std::string line;
    bool kept = false;
    try {
        line = format(level, message, request_id, at);
        const std::scoped_lock lock(mutex_);
        kept = write(line);
    } catch (const std::exception&) {
        kept = false; // no memory for it
    }
    if (!kept) {
        lost_.fetch_add(1);
        std::fwrite(line.data(), 1, line.size(), stderr);
    }
}

} // namespace ulsp::core
