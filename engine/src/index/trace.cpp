#include "engine/index/trace.hpp"

#include "engine/core/path_encoding.hpp"
#include "engine/render/source_block.hpp"
#include "engine/text/position.hpp"
#include "index/trace_path_win.hpp"

#include <algorithm>
#include <filesystem>
#include <unordered_map>
#include <utility>

namespace ulsp::indexer {
namespace {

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
    return detail::relative_on_local_volume(written, root);
#else
    return {};
#endif
}

} // namespace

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
        ResolvedFrame r{frame, std::nullopt, false, false, std::nullopt, false};
        std::string separators = frame.path;
        std::ranges::replace(separators, '\\', '/');
        const auto written = core::path_from_utf8(separators).lexically_normal();
        std::string normal = core::path_to_utf8(written);
        bool inside_workspace = false;
        if (written.is_absolute() && !root.empty()) {
            const auto inside = workspace_relative(written, root);
            if (!inside.empty()) {
                normal = core::path_to_utf8(inside);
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
        r.unindexed = inside_workspace && !r.file;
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
