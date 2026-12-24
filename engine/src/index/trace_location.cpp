#include "trace_location.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <system_error>

namespace ulsp::indexer::trace_detail {

std::optional<std::uint32_t> number(std::string_view text, bool allow_zero) {
    std::uint32_t n = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), n);
    if (ec != std::errc{} || end != text.data() + text.size() || (!allow_zero && n == 0)) {
        return std::nullopt;
    }
    return n;
}

/// A file name ends in `.<ext>` (letters/digits); rules out `host:8080`.
bool has_extension(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    const std::string_view base = slash == std::string_view::npos ? path : path.substr(slash + 1);
    const auto dot = base.rfind('.');
    return dot != std::string_view::npos && dot > 0 && dot + 1 < base.size() &&
           std::all_of(base.begin() + static_cast<std::ptrdiff_t>(dot + 1), base.end(),
                       [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; });
}

namespace {

// MSVC emits path(line[,column]) before the diagnostic's colon.
std::optional<TraceFrame> msvc_location(std::string_view origin) {
    const auto close = origin.find_last_not_of(" \t");
    if (close == std::string_view::npos || origin[close] != ')') {
        return std::nullopt;
    }
    const auto open = origin.rfind('(', close);
    if (open == std::string_view::npos) {
        return std::nullopt;
    }
    const auto path = origin.substr(0, open);
    const auto coords = origin.substr(open + 1, close - open - 1);
    const auto comma = coords.find(',');
    const auto line = number(coords.substr(0, comma));
    const auto column = comma == std::string_view::npos ? std::optional<std::uint32_t>{0}
                                                        : number(coords.substr(comma + 1));
    const auto relative = path.size() > 1 && path[1] == ':' ? path.substr(2) : path;
    if (!line || !column || !has_extension(path) ||
        !std::ranges::all_of(relative, location_path_char)) {
        return std::nullopt;
    }
    return TraceFrame{std::string(path), *line, 0, *column};
}

} // namespace

/// `<path>:<line>[:<col>]` at the start of a line (a compiler or linter
/// location), the path taken whole even when it holds spaces.
std::optional<TraceFrame> location_frame(std::string_view line) {
    line.remove_prefix(std::min(line.find_first_not_of(" \t"), line.size()));
    const auto project = line.find_first_not_of("0123456789");
    if (project != 0 && project != std::string_view::npos && line[project] == '>') {
        line.remove_prefix(project + 1);
        line.remove_prefix(std::min(line.find_first_not_of(" \t"), line.size()));
    }
    if (line.starts_with("--> ")) {
        line.remove_prefix(4);
    }
    constexpr std::string_view panic = " panicked at ";
    auto panic_start = std::string_view::npos;
    if (line.starts_with("thread '")) {
        const auto plain = line.find("' panicked at ", 8);
        if (plain != std::string_view::npos) {
            panic_start = plain + 1;
        } else if (const auto id = line.find("' (", 8); id != std::string_view::npos) {
            const auto digits = line.find_first_not_of("0123456789", id + 3);
            if (digits != id + 3 && digits != std::string_view::npos &&
                line.substr(digits).starts_with(") panicked at ")) {
                panic_start = digits + 1;
            }
        }
    }
    const bool rust = line.starts_with("at ") || panic_start != std::string_view::npos;
    if (rust) {
        line.remove_prefix(panic_start == std::string_view::npos ? 3 : panic_start + panic.size());
    }
    const bool drive = line.size() > 2 && line[1] == ':' && (line[2] == '\\' || line[2] == '/');
    // Colons are valid in these paths only in the drive prefix. If the first
    // remaining colon does not begin a location, no later one can.
    const auto colon = line.find(':', drive ? 2 : 0);
    if (colon == std::string_view::npos) {
        return std::nullopt;
    }
    const auto path = line.substr(0, colon);
    if (!rust) {
        if (auto frame = msvc_location(path)) {
            return frame;
        }
    }
    const auto relative = drive ? path.substr(2) : path;
    if ((rust && !path.ends_with(".rs")) || !has_extension(path) ||
        !std::ranges::all_of(relative, location_path_char)) {
        return std::nullopt;
    }

    auto end = colon + 1;
    while (end < line.size() && digit(line[end])) {
        ++end;
    }
    const auto line_number = number(line.substr(colon + 1, end - colon - 1)).value_or(0);
    if (line_number == 0 ||
        (end < line.size() && line[end] != ':' && line[end] != ' ' && line[end] != '\t')) {
        return std::nullopt;
    }

    std::uint32_t column = 0;
    if (end < line.size() && line[end] == ':') {
        const auto begin = ++end;
        while (end < line.size() && digit(line[end])) {
            ++end;
        }
        column = number(line.substr(begin, end - begin)).value_or(0);
    }
    if (end < line.size() && line[end] == ')' && path.find(" (") != std::string_view::npos &&
        std::ranges::count(path, '(') > std::ranges::count(path, ')')) {
        return std::nullopt; // a diagnostic wrapper, not part of the path
    }
    return TraceFrame{std::string(path), line_number, 0, column};
}

} // namespace ulsp::indexer::trace_detail
