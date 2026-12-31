// Where a change starts: "these lines changed" (a unified diff), or whole
// files, as graph nodes for impact.cpp to walk from.
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/unread_files.hpp"
#include "index/diff_lines.hpp"
#include "index/gone_definitions.hpp"
#include "index/unified_diff.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

std::vector<std::uint32_t> seeds_for_files(const IndexSnapshot& snap,
                                           const std::vector<std::string>& paths,
                                           std::vector<std::string>& unknown) {
    std::vector<std::uint32_t> seeds;
    for (const std::string& path : paths) {
        const auto file = snap.file_index(path);
        if (!file || snap.file_node(*file) == kNoIndex) {
            unknown.push_back(path);
            continue;
        }
        seeds.push_back(snap.file_node(*file));
        for (const Row r : snap.rows_of_file(*file)) {
            seeds.push_back(snap.row_node(r));
        }
    }
    return seeds;
}

std::vector<std::uint32_t> seeds_for_changes(const IndexSnapshot& snap, const LineRanges& changes,
                                             std::vector<std::string>& unknown) {
    constexpr Row top = analysis::index::SymbolTable::kNoRow;
    const auto& t = snap.symbols();
    std::set<std::uint32_t> seeds;
    for (const auto& [path, ranges] : changes) {
        const auto file = snap.file_index(path);
        // Not `package.json`: read for its settings, and nothing in it is a node.
        const bool has_nodes = file && snap.file_node(*file) != kNoIndex;
        const bool whole = ranges.empty() ||
                           std::ranges::any_of(ranges, [](const auto& r) { return r.first == 0; });
        if (whole || !has_nodes) {
            const auto more = seeds_for_files(snap, {path}, unknown);
            seeds.insert(more.begin(), more.end());
            continue;
        }

        struct Children {
            std::vector<Row> rows; // in line order, as rows are
            /// Per row: the last line (1-based) of it and all before it.
            std::vector<std::uint32_t> reach;
        };

        std::map<Row, Children> children;
        for (const Row r : snap.rows_of_file(*file)) {
            auto& [rows, reach] = children[t.parent[r]];
            rows.push_back(r);
            reach.push_back(std::max(reach.empty() ? 0U : reach.back(), t.end_line[r] + 1));
        }

        // Down to the definitions that hold each line, a level at a time.
        struct Part {
            Row owner;
            std::uint32_t first; // 1-based
            std::uint32_t last;
        };

        std::vector<Part> parts;
        for (const auto& [first, last] : ranges) {
            parts.push_back({top, first, last});
        }
        while (!parts.empty()) {
            const Part part = parts.back();
            parts.pop_back();
            std::uint32_t next = part.first; // the first line no child has yet
            bool own = false;
            const auto& [rows, reach] = children[part.owner];
            const auto first = std::ranges::lower_bound(reach, part.first) - reach.begin();
            for (const Row child : std::span(rows).subspan(static_cast<std::size_t>(first))) {
                if (t.start_line[child] + 1 > part.last) {
                    break;
                }
                const std::uint32_t begin = std::max(t.start_line[child] + 1, part.first);
                const std::uint32_t end = std::min(t.end_line[child] + 1, part.last);
                if (begin > end) {
                    continue;
                }
                own = own || begin > next;
                next = std::max(next, end + 1);
                parts.push_back({child, begin, end});
            }
            if (own || next <= part.last) {
                seeds.insert(part.owner == top ? snap.file_node(*file) : snap.row_node(part.owner));
            }
        }
    }
    seeds.erase(kNoIndex);
    return {seeds.begin(), seeds.end()};
}

namespace {

/// The file at `path` as it was before `diff`, where that says it: all that a deleted one had, and
/// what one had that it renames and leaves as it is.
std::optional<EarlierText> before_whole(const DiffFile& diff, std::string_view text) {
    if (!diff.hunks.empty()) {
        auto out = lines_before(diff);
        out.whole = true; // each of its lines went
        return out;
    }
    return diff.from.empty() ? std::nullopt : std::optional(EarlierText{.text = std::string(text)});
}

} // namespace

DiffSeeds seeds_for_diff(const IndexSnapshot& snap, const std::filesystem::path& root,
                         std::string_view diff, const DiffAsk& ask) {
    DiffSeeds out;
    const auto files = parse_unified_diff(diff);
    out.files = files.size();
    LineRanges changes;
    std::set<std::uint32_t> tops;
    std::vector<EarlierFile> earlier;
    for (const auto& changed : files) {
        const auto& path = changed.first;
        const auto& file = changed.second;
        auto& ranges = changes[path]; // none: the whole file
        const auto indexed = snap.file_index(path);
        const auto was = [&](EarlierText text) {
            earlier.push_back({file.from.empty() ? path : file.from, path, std::move(text)});
        };
        const bool renamed = !file.from.empty();
        if (renamed && snap.file_index(file.from)) {
            changes[file.from]; // the index is of before the diff
        }
        const auto on_disk = core::path_from_utf8(path);
        std::optional<core::MappedFile> held; // not of data, which may be of any size
        if (!workspace::over_index_limit(root / on_disk)) {
            if (auto read = core::MappedFile::open_beneath(root, on_disk)) {
                held.emplace(std::move(read.value()));
            }
        }
        const auto text = held ? held->view() : std::string_view{};
        if (cut_short(file, text)) {
            out.cut.push_back(path);
        }
        const bool whole = file.whole || (file.hunks.empty() && !file.torn);
        if (whole || !indexed) {
            if (auto before =
                    whole ? before_whole(file, text) : std::optional(lines_before(file))) {
                was(std::move(*before));
            }
            continue;
        }
        const auto& record = *snap.files()[*indexed];
        const bool bare = snap.rows_of_file(*indexed).empty(); // the file is all that changed
        if (bare && (record.is_config() || !why_unread(record).empty())) {
            continue; // what it defines nobody read, so that nothing is known to be gone
        }
        auto lines = changed_lines(file, text, record.content);
        if (!lines) {
            was(lines_before(file));
        } else if (lines->before) {
            was(std::move(*lines->before));
        }
        if (bare) {
            continue;
        }
        if (!lines) {
            out.taken_whole.push_back(path);
            continue;
        }
        if (lines->top) {
            tops.insert(snap.file_node(*indexed));
        }
        ranges = std::move(lines->ranges);
        if (ranges.empty()) {
            changes.erase(path); // the top of the file, and no line of it
        }
    }
    const auto held = seeds_for_changes(snap, changes, out.unknown);
    tops.insert(held.begin(), held.end());
    out.nodes.assign(tops.begin(), tops.end());
    out.gone = gone_from(snap, root, earlier, ask);
    return out;
}

std::vector<std::uint32_t> with_every_place(const IndexSnapshot& snap,
                                            std::vector<std::uint32_t> seeds) {
    const auto& t = snap.symbols();
    std::set<std::uint32_t> out(seeds.begin(), seeds.end());
    std::set<std::uint32_t> placed; // of one symbol the first asks for all
    for (const auto seed : seeds) {
        const Row row = snap.graph().ref(seed).row;
        if (row == kNoIndex || !analysis::graph::names_type(t.kind[row]) || placed.contains(seed)) {
            continue;
        }
        const auto places = nodes_of(snap, whole_symbol(snap, {row}));
        placed.insert(places.begin(), places.end());
        out.insert(places.begin(), places.end());
    }
    return {out.begin(), out.end()};
}

} // namespace ulsp::indexer
