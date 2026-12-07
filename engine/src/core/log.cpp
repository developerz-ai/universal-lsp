#include "engine/core/log.hpp"

#include "engine/core/error.hpp"

#include <chrono>
#include <cstdio>
#include <format>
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

void append_json_escaped(std::string& out, std::string_view text) {
    for (const char c : text) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                out += std::format("\\u{:04x}", static_cast<unsigned>(c));
            } else {
                out += c;
            }
        }
    }
}

Logger::Logger(LogConfig config, const Clock& clock) : config_(std::move(config)), clock_(clock) {
    if (config_.file.empty()) {
        return;
    }
    if (config_.max_file_bytes == 0) {
        throw ConfigError("core::Logger", "log max_file_bytes is 0 for " + config_.file.string(),
                          "set a positive size cap; an uncapped log is not an option");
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
    std::error_code ec;
    if (config_.keep_rotated == 0) {
        std::filesystem::remove(config_.file, ec);
    } else {
        std::filesystem::remove(numbered(config_.keep_rotated), ec);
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
    written_ += line.size();
}

void Logger::log(LogLevel level, std::string_view message, std::string_view request_id) {
    if (!enabled(level)) {
        return;
    }
    const auto ts = std::chrono::floor<std::chrono::milliseconds>(clock_.wall_now());
    std::string line = std::format(R"({{"ts":"{:%FT%T}Z","level":"{}")", ts, to_string(level));
    if (!request_id.empty()) {
        line += R"(,"req":")";
        append_json_escaped(line, request_id);
        line += '"';
    }
    line += R"(,"msg":")";
    append_json_escaped(line, message);
    line += "\"}\n";
    const std::scoped_lock lock(mutex_);
    write_line(line);
}

} // namespace ulsp::core
