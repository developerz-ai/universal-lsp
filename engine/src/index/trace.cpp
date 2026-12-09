#include "engine/index/trace.hpp"

#include "engine/render/source_block.hpp"
#include "engine/text/position.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <filesystem>
#include <system_error>
#include <unordered_map>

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

std::optional<std::uint32_t> number(std::string_view text) {
    std::uint32_t n = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), n);
    if (ec != std::errc{} || end != text.data() + text.size() || n == 0) {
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
    const bool drive = line.size() > 2 && line[1] == ':' && (line[2] == '\\' || line[2] == '/');
    if (line.starts_with("at ")) {
        return std::nullopt; // V8 frames are parsed with their column encoding
    }
    for (std::size_t colon = line.find(':', 2); colon != std::string_view::npos;
         colon = line.find(':', colon + 1)) {
        std::size_t n = colon + 1;
        while (n < line.size() && digit(line[n])) {
            ++n;
        }
        const std::string_view path = line.substr(0, colon);
        const auto num =
            n == colon + 1 ? std::nullopt : number(line.substr(colon + 1, n - colon - 1));
        const auto relative = drive ? path.substr(2) : path;
        if (!num || !has_extension(path) ||
            !std::ranges::all_of(relative,
                                 [](char c) { return c == ' ' || (c != ':' && path_char(c)); }) ||
            (n < line.size() && line[n] != ':' && line[n] != ' ' && line[n] != '\t')) {
            continue;
        }
        const std::uint32_t line_number = *num;
        std::uint32_t column = 0;
        if (n < line.size() && line[n] == ':') {
            std::size_t c = n + 1;
            while (c < line.size() && digit(line[c])) {
                ++c;
            }
            column = number(line.substr(n + 1, c - n - 1)).value_or(0);
        }
        return TraceFrame{std::string(path), line_number, 0, column};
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

std::optional<TraceFrame> path_frame(std::string_view token, std::string_view line) {
    constexpr std::string_view file_scheme = "file://";
    const bool url = token.starts_with(file_scheme);
    if (url) {
        token.remove_prefix(file_scheme.size());
    } else if (token.find("://") != std::string_view::npos) {
        return std::nullopt;
    }
    // <path>:<line>[:<col>][:]: split at the first ':' followed by digits
    // that is not a Windows drive letter.
    for (std::size_t colon = token.find(':'); colon != std::string_view::npos;
         colon = token.find(':', colon + 1)) {
        if (colon == 1 && std::isalpha(static_cast<unsigned char>(token[0])) != 0) {
            continue; // C:\...
        }
        std::size_t n = colon + 1;
        while (n < token.size() && digit(token[n])) {
            ++n;
        }
        if (n == colon + 1 || (n < token.size() && token[n] != ':')) {
            continue;
        }
        const std::string_view path = token.substr(0, colon);
        const auto num = number(token.substr(colon + 1, n - colon - 1));
        if (num && has_extension(path)) {
            const std::uint32_t line_number = *num;
            std::uint32_t column = 0;
            if (n < token.size()) { // `:<col>` after the line
                std::size_t c = n + 1;
                while (c < token.size() && digit(token[c])) {
                    ++c;
                }
                column = number(token.substr(n + 1, c - n - 1)).value_or(0);
            }
            std::string decoded = url ? percent_decoded(path) : std::string(path);
#if defined(_WIN32)
            if (url && decoded.size() > 3 && decoded[0] == '/' && decoded[2] == ':' &&
                decoded[3] == '/' && std::isalpha(static_cast<unsigned char>(decoded[1])) != 0) {
                decoded.erase(0, 1);
            }
#endif
            const bool v8 = v8_location(line, decoded);
            return TraceFrame{std::move(decoded), line_number, 0, column, v8};
        }
        break;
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
    return path_frame(line.substr(start + 2, end - start - 2), line);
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

/// How many trailing path segments of `given` equal the end of `indexed`
/// ('/' and '\\' both separate); 0 when even the file name differs.
std::size_t suffix_segments(std::string_view given, std::string_view indexed) {
    std::size_t matched = 0;
    while (!given.empty() && !indexed.empty()) {
        const auto gs = given.find_last_of("/\\");
        const auto is = indexed.rfind('/');
        const std::string_view g = gs == std::string_view::npos ? given : given.substr(gs + 1);
        const std::string_view x = is == std::string_view::npos ? indexed : indexed.substr(is + 1);
        if (g == "." && gs != std::string_view::npos) {
            given = given.substr(0, gs);
            continue;
        }
        if (g != x) {
            break;
        }
        ++matched;
        if (gs == std::string_view::npos || is == std::string_view::npos) {
            break;
        }
        given = given.substr(0, gs);
        indexed = indexed.substr(0, is);
    }
    return matched;
}

/// Path segments, '.' and empty ones skipped ('/' and '\\' both separate).
std::size_t segments(std::string_view path) {
    std::size_t n = 0;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= path.size(); ++i) {
        if (i == path.size() || path[i] == '/' || path[i] == '\\') {
            const std::string_view seg = path.substr(start, i - start);
            n += seg.empty() || seg == "." ? 0U : 1U;
            start = i + 1;
        }
    }
    return n;
}

std::string_view basename(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

std::filesystem::path workspace_relative(const std::filesystem::path& written,
                                         const std::filesystem::path& root) {
    auto relative = written.lexically_relative(root);
    if (!relative.empty() && *relative.begin() != "..") {
        return relative;
    }
#if defined(_WIN32)
    // Compare the existing root prefix by identity so the volume decides whether
    // different spellings match. The traced leaf itself may no longer exist.
    std::filesystem::path prefix;
    auto part = written.begin();
    for (const auto& component : root) {
        if (!component.empty()) {
            if (part == written.end()) {
                return {};
            }
            prefix /= *part++;
        }
    }
    std::error_code ec;
    if (std::filesystem::equivalent(prefix, root, ec)) {
        relative.clear();
        for (; part != written.end(); ++part) {
            relative /= *part;
        }
        return relative.empty() ? std::filesystem::path(".") : relative;
    }
#endif
    return {};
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

std::optional<Row> enclosing_definition(const IndexSnapshot& snap, std::uint32_t file,
                                        std::uint32_t line, std::optional<std::uint32_t> byte) {
    const auto& t = snap.symbols();
    std::optional<Row> best;
    for (const auto r : snap.rows_of_file(file)) {
        const bool contains = byte ? t.start_byte[r] <= *byte && *byte < t.end_byte[r]
                                   : t.start_line[r] <= line && line <= t.end_line[r];
        if (t.live(r) && contains && (!best || t.start_byte[r] >= t.start_byte[*best])) {
            best = r;
        }
    }
    return best;
}

namespace {

/// Convert the V8 wire column into a source byte offset. A stale source or
/// a column inside a surrogate pair falls back to the line.
std::optional<std::uint32_t> frame_byte(const render::SourceFile& source, const TraceFrame& frame) {
    if (source.state() != render::SourceFile::State::fresh || frame.line > source.line_count()) {
        return std::nullopt;
    }
    const auto column = text::column_to_byte(source.line(frame.line), frame.column - 1,
                                             text::PositionEncoding::utf16);
    return column ? std::optional<std::uint32_t>(source.line_start(frame.line) + column.value())
                  : std::nullopt;
}

} // namespace

std::vector<ResolvedFrame> resolve_trace(const IndexSnapshot& snap,
                                         const std::filesystem::path& root,
                                         const std::vector<TraceFrame>& frames,
                                         const std::function<bool()>& expired) {
    // Candidates by file name, built once: a frame looks at its namesakes only.
    std::unordered_map<std::string_view, std::vector<std::uint32_t>> by_name;
    for (std::uint32_t f = 0; f < snap.files().size(); ++f) {
        by_name[basename(snap.files()[f]->path)].push_back(f);
    }
    std::vector<ResolvedFrame> out;
    std::unordered_map<std::uint32_t, render::SourceFile> sources;
    for (const TraceFrame& frame : frames) {
        if (expired && expired()) {
            break; // the caller's deadline: the frames so far are the answer
        }
        ResolvedFrame r{frame, std::nullopt, false, false, std::nullopt};
        std::string separators = frame.path;
        std::ranges::replace(separators, '\\', '/');
        const auto written = std::filesystem::path(separators).lexically_normal();
        std::string normal = written.generic_string();
        bool inside_workspace = false;
        if (written.is_absolute() && !root.empty()) {
            const auto inside = workspace_relative(written, root);
            if (!inside.empty()) {
                normal = inside.generic_string();
                inside_workspace = true;
            }
        }
        if (const auto exact = snap.file_index(normal)) {
            r.file = exact;
        } else if (!inside_workspace) {
            const std::size_t given = segments(normal);
            std::size_t best = 0;
            const auto it = by_name.find(basename(normal));
            for (const std::uint32_t f :
                 it == by_name.end() ? std::vector<std::uint32_t>{} : it->second) {
                const std::size_t score = suffix_segments(normal, snap.files()[f]->path);
                // Directories named: at least one must match besides the name.
                if (score == 0 || (given > 1 && score < 2) || score < best) {
                    continue;
                }
                r.ambiguous = score == best;
                if (score > best) {
                    best = score;
                    r.file = f;
                }
            }
            r.suffix_only = r.file.has_value() && given > 1;
        }
        if (r.file && !r.ambiguous) {
            const auto file = *r.file;
            std::optional<std::uint32_t> byte;
            if (frame.v8_column && frame.column > 0 && !root.empty()) {
                auto it = sources.find(file);
                if (it == sources.end()) {
                    it = sources.emplace(file, render::SourceFile::read(root, *snap.files()[file]))
                             .first;
                }
                byte = frame_byte(it->second, frame);
            }
            r.symbol = enclosing_definition(snap, file, frame.line - 1, byte);
        }
        out.push_back(std::move(r));
    }
    return out;
}

} // namespace ulsp::indexer
