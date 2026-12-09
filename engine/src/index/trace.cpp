#include "engine/index/trace.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <filesystem>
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

/// The first `<path>:<line>` token on the line whose path has an extension
/// and is not a URL. `file://` prefixes are stripped (Node ESM frames).
std::optional<TraceFrame> generic_frame(std::string_view line) {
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
        std::string_view token = line.substr(i, end - i);
        i = end;
        constexpr std::string_view file_scheme = "file://";
        const bool url = token.starts_with(file_scheme);
        if (url) {
            token.remove_prefix(file_scheme.size());
        } else if (token.find("://") != std::string_view::npos) {
            continue;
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
                return TraceFrame{url ? percent_decoded(path) : std::string(path), *num, 0};
            }
            break;
        }
    }
    return std::nullopt;
}

/// `at a.b.C.m(File.java:12)` (Java, Kotlin, C#'s `in File.cs:line 12` is generic-ish).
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
                                        std::uint32_t line) {
    const auto& t = snap.symbols();
    std::optional<Row> best;
    for (const auto r : snap.rows_of_file(file)) {
        if (t.live(r) && t.start_line[r] <= line && line <= t.end_line[r] &&
            (!best || t.start_line[r] >= t.start_line[*best])) {
            best = r;
        }
    }
    return best;
}

std::vector<ResolvedFrame> resolve_trace(const IndexSnapshot& snap,
                                         const std::vector<TraceFrame>& frames,
                                         const std::function<bool()>& expired) {
    // Candidates by file name, built once: a frame looks at its namesakes only.
    std::unordered_map<std::string_view, std::vector<std::uint32_t>> by_name;
    for (std::uint32_t f = 0; f < snap.files().size(); ++f) {
        by_name[basename(snap.files()[f]->path)].push_back(f);
    }
    std::vector<ResolvedFrame> out;
    for (const TraceFrame& frame : frames) {
        if (expired && expired()) {
            break; // the caller's deadline: the frames so far are the answer
        }
        ResolvedFrame r{frame, std::nullopt, false, std::nullopt};
        const std::size_t given = segments(frame.path);
        // Rank: the exact workspace-relative path, then the most trailing
        // segments matched (`pkg/store.py` is `vendor/pkg/store.py` before
        // `store.py`). A frame with directories must match all of them or the
        // whole indexed path: `/usr/lib/service.py` is not `pkg/service.py`. A
        // bare file name may match any namesake.
        const std::string exact =
            std::filesystem::path(frame.path).lexically_normal().generic_string();
        std::pair<bool, std::size_t> best{false, 0};
        const auto it = by_name.find(basename(frame.path));
        for (const std::uint32_t f :
             it == by_name.end() ? std::vector<std::uint32_t>{} : it->second) {
            const std::string_view path = snap.files()[f]->path;
            const std::size_t score = suffix_segments(frame.path, path);
            const bool whole = score == segments(path);
            if (score == 0 || (!whole && score < given)) {
                continue;
            }
            const std::pair<bool, std::size_t> rank{path == exact, score};
            if (rank < best) {
                continue;
            }
            r.ambiguous = rank == best;
            if (best < rank) {
                best = rank;
                r.file = f;
            }
        }
        if (r.file && !r.ambiguous) {
            r.symbol = enclosing_definition(snap, *r.file, frame.line - 1);
        }
        out.push_back(std::move(r));
    }
    return out;
}

} // namespace ulsp::indexer
