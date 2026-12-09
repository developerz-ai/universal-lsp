#include "engine/index/trace.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <utility>

namespace ulsp::indexer {
namespace {

bool digit(char c) {
    return c >= '0' && c <= '9';
}

/// Characters a path token may hold: anything but whitespace, quotes and
/// the brackets traces wrap frames in.
bool path_char(char c) {
    constexpr std::string_view stop = " \t\"'()<>[]{},;`";
    return stop.find(c) == std::string_view::npos;
}

// Compiler and sanitizer locations delimit the whole path, including spaces
// and common route directory decorations.
bool location_path_char(char c) {
    return c == ' ' || c == '(' || c == ')' || c == '[' || c == ']' || (c != ':' && path_char(c));
}

/// A file URL's path, percent-decoded (`my%20dir` is `my dir`); a malformed
/// escape stays as written.
std::string percent_decoded(std::string_view text) {
    const auto hex = [](char c) {
        return c >= '0' && c <= '9'   ? c - '0'
               : c >= 'a' && c <= 'f' ? c - 'a' + 10
               : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                      : -1;
    };
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() && hex(text[i + 1]) >= 0 &&
            hex(text[i + 2]) >= 0) {
            out += static_cast<char>((hex(text[i + 1]) << 4) | hex(text[i + 2]));
            i += 2;
        } else {
            out += text[i];
        }
    }
    return out;
}

std::optional<std::uint32_t> number(std::string_view text, bool allow_zero = false) {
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

/// `File "<path>", line <n>` (Python).
std::optional<TraceFrame> python_frame(std::string_view line) {
    const auto at = line.find("File \"");
    if (at == std::string_view::npos) {
        return std::nullopt;
    }
    const auto start = at + 6;
    const auto close = line.find('"', start);
    if (close == std::string_view::npos) {
        return std::nullopt;
    }
    std::string_view rest = line.substr(close + 1);
    constexpr std::string_view marker = ", line ";
    if (!rest.starts_with(marker)) {
        return std::nullopt;
    }
    rest.remove_prefix(marker.size());
    std::size_t n = 0;
    while (n < rest.size() && digit(rest[n])) {
        ++n;
    }
    const auto num = number(rest.substr(0, n));
    if (!num) {
        return std::nullopt;
    }
    return TraceFrame{std::string(line.substr(start, close - start)), *num, 0};
}

/// `<path>:<line>[:<col>]` at the start of a line (a compiler or linter
/// location), the path taken whole even when it holds spaces.
std::optional<TraceFrame> location_frame(std::string_view line) {
    while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
        line.remove_prefix(1);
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

// Plain symbols end at the first space. Demangled signatures can contain
// multiword names and nested parameter lists.
std::string_view after_asan_symbol(std::string_view frame) {
    const auto space = frame.find(' ');
    const bool named_operator = frame.substr(0, space) == "operator";
    const auto scope = frame.find("::");
    std::size_t depth = 0;
    for (std::size_t i = 0; i < frame.size(); ++i) {
        const auto c = frame[i];
        if (depth == 0 && (c == '/' || c == '\\')) {
            break;
        }
        if (c == '(' && (depth != 0 || i < space || named_operator || scope < i)) {
            ++depth;
        } else if (c == ')' && depth != 0) {
            --depth;
            if (depth != 0 || !frame.substr(i + 1).starts_with(' ')) {
                continue;
            }
            auto rest = frame.substr(i + 2);
            for (auto end = rest.find(' '); end != std::string_view::npos; end = rest.find(' ')) {
                const auto word = rest.substr(0, end);
                if (word != "const" && word != "volatile" && word != "&" && word != "&&") {
                    break;
                }
                rest.remove_prefix(end + 1);
            }
            return rest;
        }
    }
    return space == std::string_view::npos ? std::string_view{} : frame.substr(space + 1);
}

/// An ASan stack frame starts with its frame number and instruction address.
std::optional<TraceFrame> asan_frame(std::string_view line) {
    const auto first = line.find_first_not_of(" \t");
    if (first == std::string_view::npos || line[first] != '#') {
        return std::nullopt;
    }
    const auto space = line.find(' ', first);
    if (space == std::string_view::npos || space <= first + 1 ||
        !std::ranges::all_of(line.substr(first + 1, space - first - 1), digit) ||
        !line.substr(space + 1).starts_with("0x")) {
        return std::nullopt;
    }
    // Keep the first possible start until a character makes that path invalid.
    // A numeric suffix is checked once for that segment, even when it has spaces.
    constexpr auto missing = std::string_view::npos;
    std::size_t start = missing;
    for (std::size_t i = space + 1; i < line.size(); ++i) {
        const char c = line[i];
        if (line[i - 1] == ' ') {
            const bool drive = i + 2 < line.size() && line[i + 1] == ':' &&
                               (line[i + 2] == '/' || line[i + 2] == '\\');
            if (drive || (start == missing && (c == '/' || c == '\\'))) {
                start = i;
                i += drive ? 1 : 0;
                continue;
            }
        }
        if (start == missing) {
            continue;
        }
        if (c == ':') {
            auto end = i + 1;
            while (end < line.size() && digit(line[end])) {
                ++end;
            }
            if (end > i + 1 &&
                (end == line.size() || line[end] == ':' || line[end] == ' ' || line[end] == '\t')) {
                if (end < line.size() && line[end] == ':') {
                    ++end;
                    while (end < line.size() && digit(line[end])) {
                        ++end;
                    }
                }
                if (auto frame = location_frame(line.substr(start, end - start))) {
                    return frame;
                }
            }
            start = missing;
        } else if (!location_path_char(c)) {
            start = missing;
        }
    }
    const auto address_end = line.find(' ', space + 1);
    if (address_end != missing && line.substr(address_end).starts_with(" in ")) {
        return location_frame(after_asan_symbol(line.substr(address_end + 4)));
    }
    return std::nullopt;
}

bool v8_location(std::string_view line, std::string_view path) {
    const auto first = line.find_first_not_of(" \t");
    const auto dot = path.rfind('.');
    if (first == std::string_view::npos || !line.substr(first).starts_with("at ") ||
        dot == std::string_view::npos) {
        return false;
    }
    const auto ext = path.substr(dot);
    return ext == ".js" || ext == ".mjs" || ext == ".cjs" || ext == ".jsx" || ext == ".ts" ||
           ext == ".mts" || ext == ".cts" || ext == ".tsx";
}

std::optional<TraceFrame> file_url_frame(std::string_view token, std::string_view line) {
    // File URLs carry the location at the end of the frame. Query/fragment
    // fields may contain colons, so bound the number of numeric suffix reads.
    auto colon = token.rfind(':');
    if (colon == std::string_view::npos) {
        return std::nullopt;
    }
    const auto last = number(token.substr(colon + 1), /*allow_zero=*/true);
    if (!last) {
        return std::nullopt;
    }
    auto line_number = *last;
    std::uint32_t column = 0;
    const auto prefix = token.substr(0, colon);
    const auto previous = prefix.rfind(':');
    if (previous != std::string_view::npos) {
        const auto first = number(prefix.substr(previous + 1)).value_or(0);
        if (first != 0) {
            column = line_number;
            line_number = first;
            colon = previous;
        }
    }
    auto path = token.substr(0, colon);
    path = path.substr(0, path.find_first_of("?#"));
    if (line_number == 0 || !has_extension(path)) {
        return std::nullopt;
    }
    std::string decoded = percent_decoded(path);
#if defined(_WIN32)
    if (decoded.size() > 3 && decoded[0] == '/' && decoded[2] == ':' && decoded[3] == '/' &&
        std::isalpha(static_cast<unsigned char>(decoded[1])) != 0) {
        decoded.erase(0, 1);
    }
#endif
    const bool v8 = v8_location(line, decoded);
    return TraceFrame{std::move(decoded), line_number, 0, column, v8};
}

std::optional<TraceFrame> path_frame(std::string_view token, std::string_view line) {
    constexpr std::string_view file_scheme = "file://";
    if (token.starts_with(file_scheme)) {
        return file_url_frame(token.substr(file_scheme.size()), line);
    }
    if (token.find("://") != std::string_view::npos) {
        return std::nullopt;
    }
    // <path>:<line>[:<col>][:]: split at the first ':' followed by digits
    // that is not a Windows drive letter.
    for (std::size_t colon = token.find(':'); colon != std::string_view::npos;
         colon = token.find(':', colon + 1)) {
        if (colon == 1 && std::isalpha(static_cast<unsigned char>(token[0])) != 0) {
            continue; // Windows drive
        }
        std::size_t n = colon + 1;
        while (n < token.size() && digit(token[n])) {
            ++n;
        }
        if (n == colon + 1 || (n < token.size() && token[n] != ':')) {
            continue;
        }
        const auto path = token.substr(0, colon);
        const auto line_number = number(token.substr(colon + 1, n - colon - 1)).value_or(0);
        if (line_number == 0 || !has_extension(path)) {
            return std::nullopt;
        }
        std::uint32_t column = 0;
        if (n < token.size()) {
            std::size_t c = n + 1;
            while (c < token.size() && digit(token[c])) {
                ++c;
            }
            column = number(token.substr(n + 1, c - n - 1)).value_or(0);
        }
        return TraceFrame{std::string(path), line_number, 0, column, v8_location(line, path)};
    }
    return std::nullopt;
}

/// A parenthesized location can contain a path with spaces.
std::optional<TraceFrame> parenthesized_frame(std::string_view line) {
    const auto start = line.find(" (");
    const auto end = line.rfind(')');
    if (start == std::string_view::npos || end == std::string_view::npos || end <= start + 2) {
        return std::nullopt;
    }
    auto path = line.substr(start + 2, end - start - 2);
    if (line.substr(line.find_first_not_of(" \t")).starts_with("at ") &&
        path.starts_with("eval at ")) {
        do {
            const auto nested = path.find(" (");
            if (nested == std::string_view::npos) {
                return std::nullopt;
            }
            path.remove_prefix(nested + 2);
        } while (path.starts_with("eval at "));
        const auto origin_end = path.find("), <anonymous>:");
        if (origin_end == std::string_view::npos) {
            return std::nullopt;
        }
        path = path.substr(0, origin_end);
    }
    return path_frame(path, line);
}

/// The first `<path>:<line>` token whose path has an extension.
std::optional<TraceFrame> generic_frame(std::string_view line) {
    const auto first = line.find_first_not_of(" \t");
    if (first != std::string_view::npos && line.substr(first).starts_with("at ")) {
        auto path = line.substr(first + 3);
        if (path.starts_with("async ")) {
            path.remove_prefix(6);
        }
        if (auto frame = path_frame(path, line); frame && frame->v8_column) {
            return frame;
        }
    }
    std::size_t i = 0;
    while (i < line.size()) {
        if (!path_char(line[i])) {
            ++i;
            continue;
        }
        std::size_t end = i;
        while (end < line.size() && path_char(line[end])) {
            ++end;
        }
        if (auto frame = path_frame(line.substr(i, end - i), line)) {
            return frame;
        }
        i = end;
    }
    return std::nullopt;
}

/// `at App.Main() in /path/Program.cs:line 12` (.NET).
std::optional<TraceFrame> dotnet_frame(std::string_view line) {
    const auto first = line.find_first_not_of(" \t");
    if (first == std::string_view::npos || !line.substr(first).starts_with("at ")) {
        return std::nullopt;
    }
    constexpr std::string_view location = ") in ";
    constexpr std::string_view marker = ":line ";
    const auto start = line.rfind(location);
    const auto suffix = line.rfind(marker);
    if (start == std::string_view::npos || suffix == std::string_view::npos ||
        suffix <= start + location.size()) {
        return std::nullopt;
    }
    const auto path = line.substr(start + location.size(), suffix - start - location.size());
    const auto num = number(line.substr(suffix + marker.size()));
    return num && has_extension(path) ? std::optional(TraceFrame{std::string(path), *num, 0})
                                      : std::nullopt;
}

/// `at a.b.C.m(File.java:12)` (Java, Kotlin).
std::optional<TraceFrame> java_frame(std::string_view line) {
    const auto open = line.rfind('(');
    const auto close = line.rfind(')');
    if (open == std::string_view::npos || close == std::string_view::npos || close < open) {
        return std::nullopt;
    }
    const std::string_view inner = line.substr(open + 1, close - open - 1);
    const auto colon = inner.rfind(':');
    if (colon == std::string_view::npos || inner.find('/') != std::string_view::npos) {
        return std::nullopt;
    }
    const auto num = number(inner.substr(colon + 1));
    const std::string_view path = inner.substr(0, colon);
    if (!num || !has_extension(path) || path.find(' ') != std::string_view::npos) {
        return std::nullopt;
    }
    return TraceFrame{std::string(path), *num, 0};
}

} // namespace

std::vector<TraceFrame> parse_trace(std::string_view text) {
    std::vector<TraceFrame> out;
    std::uint32_t number_of_line = 0;
    while (!text.empty()) {
        const auto nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        ++number_of_line;
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        auto frame = python_frame(line);
        if (!frame) {
            frame = asan_frame(line);
        }
        if (!frame) {
            frame = location_frame(line);
        }
        if (!frame) {
            frame = dotnet_frame(line);
        }
        if (!frame) {
            frame = parenthesized_frame(line);
        }
        if (!frame && line.find("at ") != std::string_view::npos) {
            frame = java_frame(line);
        }
        if (!frame) {
            frame = generic_frame(line);
        }
        if (frame) {
            frame->trace_line = number_of_line;
            out.push_back(std::move(*frame));
        }
    }
    return out;
}

} // namespace ulsp::indexer
