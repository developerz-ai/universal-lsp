#include "engine/core/log.hpp"

#include "engine/core/error.hpp"
#include "engine/core/utf8.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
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
    if (config_.file.empty()) {
        return;
    }
    open_file();
}

void Logger::open_file() {
    out_.open(config_.file, std::ios::out | std::ios::app | std::ios::binary);
    if (!out_) {
        throw IoError("core::Logger", "cannot open log file " + config_.file.string(),
                      "check the cache directory exists and is writable");
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(config_.file, ec);
    written_ = ec ? 0 : size;
}

void Logger::rotate() {
    out_.close();
    const auto numbered = [&](unsigned n) {
        auto path = config_.file;
        path += "." + std::to_string(n);
        return path;
    };
    const auto move = [&](const std::filesystem::path& from, const std::filesystem::path& to) {
        std::error_code ec;
        if (!std::filesystem::exists(from, ec)) {
            return;
        }
        std::filesystem::rename(from, to, ec);
        if (ec) {
            throw IoError("core::Logger::rotate",
                          "renaming " + from.string() + " to " + to.string() +
                              " failed: " + ec.message(),
                          "check the log directory is writable");
        }
    };
    // A failed removal must not fall through to reopening for append: that
    // file would grow past the cap forever.
    const auto remove = [&](const std::filesystem::path& path) {
        std::error_code ec;
        std::filesystem::remove(path, ec);
        if (ec) {
            throw IoError("core::Logger::rotate",
                          "removing " + path.string() + " failed: " + ec.message(),
                          "check the log directory is writable");
        }
    };
    if (config_.keep_rotated == 0) {
        remove(config_.file);
    } else {
        remove(numbered(config_.keep_rotated));
        for (unsigned n = config_.keep_rotated - 1; n >= 1; --n) {
            move(numbered(n), numbered(n + 1));
        }
        move(config_.file, numbered(1));
    }
    open_file();
}

void Logger::write_line(const std::string& line) {
    if (config_.file.empty()) {
        std::fwrite(line.data(), 1, line.size(), stderr);
        return;
    }
    if (written_ > 0 && written_ + line.size() > config_.max_file_bytes) {
        rotate();
    }
    out_.write(line.data(), static_cast<std::streamsize>(line.size()));
    out_.flush();
    if (!out_) {
        throw IoError("core::Logger",
                      "writing " + std::to_string(line.size()) + " bytes to " +
                          config_.file.string() + " failed",
                      "check the disk has space and the log file is writable");
    }
    written_ += line.size();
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
                 std::source_location at) {
    if (!enabled(level)) {
        return;
    }
    const std::string line = format(level, message, request_id, at);
    const std::scoped_lock lock(mutex_);
    write_line(line);
}

} // namespace ulsp::core
