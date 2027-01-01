#include "engine/index/trace.hpp"

#include "analysis/graph/vocabulary.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/render/source_block.hpp"
#include "engine/text/position.hpp"
#include "index/name_subject.hpp"
#include "index/name_syntax.hpp"
#include "index/trace_path_win.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <ranges>
#include <system_error>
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

/// `path` from `root` on, by their spelling alone; empty when it is not below it.
std::filesystem::path below(const std::filesystem::path& root, const std::filesystem::path& path) {
    auto relative = path.lexically_relative(root);
    return relative.empty() || *relative.begin() == ".." ? std::filesystem::path{} : relative;
}

/// The same when it leads below `root` by links, as `/tmp` and `/var` are on macOS and a checkout
/// may be anywhere. The file itself need not be there, nor all of its directories.
std::filesystem::path led_below(const std::filesystem::path& root,
                                const std::filesystem::path& path) {
#if defined(_WIN32)
    return detail::relative_on_local_volume(path.lexically_normal(), root);
#else
    std::error_code ec;
    const auto parent = std::filesystem::weakly_canonical(path.parent_path(), ec);
    // One that cannot be walked (no permission, a loop) is as good as another machine's.
    return ec ? std::filesystem::path{} : below(root, parent / path.filename());
#endif
}

/// The path of a frame, as the index spells one.
struct Written {
    std::string path;
    /// Under the workspace root: that file and no namesake.
    bool inside = false;
};

/// `known`: whether there is a file of that path, asked before the disk is.
template <class Known>
Written written_in(const TraceFrame& frame, const std::filesystem::path& root, Known&& known) {
    std::string separators = frame.path;
    std::ranges::replace(separators, '\\', '/');
    const auto path = core::path_from_utf8(separators);
    Written out{.path = core::path_to_utf8(path.lexically_normal())};
    if (!path.is_absolute() || root.empty()) {
        return out;
    }
    if (const auto inside = below(root, path.lexically_normal()); !inside.empty()) {
        out = {.path = core::path_to_utf8(inside), .inside = true};
        if (known(out.path)) {
            return out;
        }
    }
    if (const auto inside = led_below(root, path); !inside.empty()) {
        out = {.path = core::path_to_utf8(inside), .inside = true};
    }
    return out;
}

/// Files by their last segment: a frame looks at its namesakes only.
template <class File>
using ByName = std::unordered_map<std::string_view, std::vector<File>>;

/// Those of `files` that share the most trailing segments with `path`, all of them.
/// Directories named: at least one must match besides the name.
template <class File, class PathOf>
std::vector<File> best_fits(const ByName<File>& files, std::string_view path, PathOf&& path_of) {
    std::vector<File> best;
    const auto namesakes = files.find(basename(path));
    if (namesakes == files.end()) {
        return best;
    }
    std::size_t most = segments(path) > 1 ? 2 : 1;
    for (const auto file : namesakes->second) {
        const auto score = suffix_segments(path, path_of(file));
        if (score > most) {
            best.clear();
            most = score;
        }
        if (score == most) {
            best.push_back(file);
        }
    }
    return best;
}

} // namespace

std::vector<std::string> files_of_trace(std::string_view trace, std::span<const std::string> files,
                                        const std::filesystem::path& root) {
    ByName<std::size_t> by_name;
    for (std::size_t i = 0; i < files.size(); ++i) {
        by_name[basename(files[i])].push_back(i);
    }
    std::vector<std::string> out;
    for (const auto& frame : parse_trace(trace)) {
        const auto known = [&](const std::string& file) {
            return std::ranges::binary_search(files, file);
        };
        const auto [path, inside] = written_in(frame, root, known);
        if (known(path)) {
            out.push_back(path);
        } else if (!inside) {
            const auto fits = best_fits(
                by_name, path, [&](std::size_t i) -> std::string_view { return files[i]; });
            for (const auto i : fits | std::views::take(2)) {
                out.push_back(files[i]);
            }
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

/// `#go` is the private `go` of a class, which V8 calls either. Where a frame has the mark no other
/// is meant.
bool is_called(const IndexSnapshot& snap, Row row, std::string_view name) {
    const auto own = snap.symbols().name(row);
    return own == name || (own.starts_with('#') && own.substr(1) == name);
}

/// Holds what is at the line of `r`, which is in `file`, against the function that the trace names.
void hold_to_name(const IndexSnapshot& snap, std::uint32_t file, ResolvedFrame& r) {
    const auto& t = snap.symbols();
    const std::string_view name = r.frame.function;
    const std::string_view compiled = r.frame.compiled;
    const auto has_compiled = [&](Row row) {
        return !compiled.empty() && is_called(snap, row, compiled);
    };
    // `get_Total` is of a property `Total`, and never of a method that is called so.
    const auto has_name = [&](Row row) {
        return is_called(snap, row, name) &&
               (compiled.empty() || !analysis::graph::callable(t.kind[row]));
    };
    // Where the trace names what one of them is in, no other is meant: `Desk.get_Total` is not that
    // of `Vault`. Any part of the name will do, for `Till.IDesk.Open` is in `Till`.
    const auto rows = snap.rows_of_file(file);
    const auto held = [&](Row row) {
        const auto owner = owner_part(t.qualified_name(row));
        return !owner.empty() && has_word(r.frame.holder, owner);
    };
    const bool by_holder = std::ranges::any_of(rows, [&](Row row) {
        return t.live(row) && (has_name(row) || has_compiled(row)) && held(row);
    });
    const auto meant = [&](Row row) { return t.live(row) && (!by_holder || held(row)); };
    for (Row row = r.symbol.value_or(kNoIndex); row != kNoIndex; row = t.parent[row]) {
        if (meant(row) && (has_name(row) || has_compiled(row))) {
            return; // `new Till()` is in its constructor, a callback in who has it
        }
    }
    const auto line = std::int64_t{r.frame.line} - 1;
    const auto nearest_of = [&](const auto& is_it) {
        std::optional<Row> nearest;
        for (const Row row : rows) {
            const auto away = [&](Row of) {
                return std::abs(std::int64_t{t.start_line[of]} - line);
            };
            if (meant(row) && is_it(row) && (!nearest || away(row) < away(*nearest))) {
                nearest = row;
            }
        }
        return nearest;
    };
    // A method that is called `get_Total` itself is what the trace says, before a property.
    auto nearest = nearest_of(has_compiled);
    if (nearest) {
        r.frame.function = r.frame.compiled;
    } else {
        nearest = nearest_of(has_name);
    }
    const bool there = nearest && !r.frame.v8_column && // whose column says which is meant
                       t.start_line[*nearest] <= line && line <= t.end_line[*nearest];
    if (there) {
        r.symbol = nearest; // of several on one line: `def b; raise; end; def a; b; end`
    } else if (nearest) {
        r.named = ResolvedFrame::Named::elsewhere;
        r.at_line = std::exchange(r.symbol, nearest);
    } else if (!r.frame.v8_column) { // V8 calls `setTimeout`'s callback `_onTimeout`
        r.named = ResolvedFrame::Named::nowhere;
    }
}

/// The innermost of the definitions at the line of `frame` that is called what it says: of several
/// methods on one line, `def b; raise; end; def a; b; end`, the one that is meant.
std::optional<Row> called_there(const IndexSnapshot& snap, std::uint32_t file,
                                const TraceFrame& frame) {
    const auto& t = snap.symbols();
    std::optional<Row> best;
    for (const Row row : snap.rows_of_file(file)) {
        if (t.live(row) && t.start_line[row] < frame.line && frame.line <= t.end_line[row] + 1 &&
            is_called(snap, row, frame.function) &&
            (!best || t.start_byte[row] >= t.start_byte[*best])) {
            best = row;
        }
    }
    return best;
}

} // namespace

std::vector<ResolvedFrame> resolve_trace(const IndexSnapshot& snap,
                                         const std::filesystem::path& root,
                                         const std::vector<TraceFrame>& frames,
                                         const std::function<bool()>& expired) {
    ByName<std::uint32_t> by_name;
    for (std::uint32_t f = 0; f < snap.files().size(); ++f) {
        by_name[basename(snap.files()[f]->path)].push_back(f);
    }
    std::vector<ResolvedFrame> out;
    std::unordered_map<std::uint32_t, render::SourceFile> sources;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        const TraceFrame& frame = frames[i];
        if (expired && expired()) {
            break; // the caller's deadline: the frames so far are the answer
        }
        ResolvedFrame r;
        r.frame = frame;
        const auto [path, inside] = written_in(frame, root, [&](const std::string& file) {
            return snap.file_index(file).has_value();
        });
        if (const auto exact = snap.file_index(path)) {
            r.file = exact;
        } else if (!inside) {
            const auto fits = best_fits(by_name, path, [&](std::uint32_t f) -> std::string_view {
                return snap.files()[f]->path;
            });
            if (!fits.empty()) {
                r.file = fits.front();
                r.ambiguous = fits.size() > 1;
                r.suffix_only = segments(path) > 1;
            }
        }
        r.unindexed = inside && !r.file;
        if (r.file && !r.ambiguous) {
            const auto file = *r.file;
            const auto source = [&]() -> const render::SourceFile& {
                auto it = sources.find(file);
                if (it == sources.end()) {
                    it = sources.emplace(file, render::SourceFile::read(root, *snap.files()[file]))
                             .first;
                }
                return it->second;
            };
            std::optional<std::uint32_t> byte;
            if (frame.v8_column && frame.column > 0 && !root.empty()) {
                byte = frame_byte(source(), frame);
            }
            r.symbol = enclosing_definition(snap, file, frame.line - 1, byte);
            if (!r.symbol && !root.empty() &&
                source().state() == render::SourceFile::State::fresh &&
                frame.line > source().line_count()) {
                r.lines = source().line_count();
            }
            // Ruby gives a method of its own (`each`) the place that calls it, the next frame's:
            // one of that name elsewhere in the file is another. In any other language two frames
            // of one line are two functions of the file. Of a trace that is cut before that frame
            // the line says it, which calls the method.
            const auto called_at_its_line = [&] {
                return i + 1 == frames.size()
                           ? !root.empty() &&
                                 source().state() == render::SourceFile::State::fresh &&
                                 has_word(source().line(frame.line), frame.function)
                           : frames[i + 1].path == frame.path && frames[i + 1].line == frame.line;
            };
            const bool runtime =
                speech(snap.files()[file]->language()) == speech("ruby") && called_at_its_line();
            if (!frame.function.empty() && runtime) {
                const auto own = called_there(snap, file, frame);
                r.symbol = own ? own : r.symbol;
            } else if (!frame.function.empty()) {
                hold_to_name(snap, file, r);
            }
        }
        out.push_back(std::move(r));
    }
    return out;
}

} // namespace ulsp::indexer
