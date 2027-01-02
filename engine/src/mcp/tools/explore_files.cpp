#include "mcp/tools/explore_files.hpp"

#include "analysis/search/query_parse.hpp"
#include "engine/core/count.hpp"
#include "engine/core/nearest.hpp"
#include "engine/core/one_line.hpp"
#include "engine/index/unread_files.hpp"
#include "engine/render/source_block.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>
#include <cstddef>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::mcp::detail {
namespace {

constexpr std::size_t files_shown = 4;

/// Takes the last name off `text`: `open`, of `Shop::Till.open`.
std::string_view take_last(std::string_view& text) {
    constexpr std::string_view separators = ".:#/\\";
    const auto end = text.find_last_not_of(separators);
    text = text.substr(0, end == text.npos ? 0 : end + 1);
    const auto before = text.find_last_of(separators);
    const auto last = before == text.npos ? text : text.substr(before + 1);
    text.remove_suffix(last.size());
    return last;
}

} // namespace

std::string not_read(const indexer::IndexSnapshot& snap, std::span<const std::uint32_t> files) {
    std::string out;
    std::size_t more = 0;
    std::size_t told = 0;
    for (const auto file : files) {
        const auto& record = *snap.files()[file];
        const std::string why = indexer::why_unread(record);
        if (why.empty()) {
            continue;
        }
        if (told++ == files_shown) {
            ++more;
            --told;
            continue;
        }
        out += (out.empty() ? "Not read: `" : ", `") + record.path + "` (" + why + ")";
    }
    out += more == 0 ? "" : ", +" + std::to_string(more) + " more";
    return out.empty() ? out : out + ". No symbol and no use in it is known.\n\n";
}

std::string not_searched(const indexer::IndexSnapshot& snap,
                         std::span<const indexer::UnsearchedFile> files) {
    std::string out;
    for (const auto& [file, changed] : files.first(std::min(files.size(), files_shown))) {
        out += (out.empty() ? "Text not searched: `" : ", `") + snap.files()[file]->path + "` (" +
               (changed ? "changed on disk since it was indexed"
                        : "the files before it are all that one answer reads") +
               ")";
    }
    out += files.size() > files_shown ? ", +" + std::to_string(files.size() - files_shown) + " more"
                                      : "";
    return out.empty() ? out : out + ". What is asked may stand there.\n\n";
}

static std::string sentence(const indexer::AbsentFile& file) {
    return "`" + core::one_line(file.path) + "` is not indexed: " + file.why;
}

std::string not_indexed(const indexer::IndexSnapshot& snap,
                        std::span<const indexer::AbsentFile> files) {
    std::string out;
    for (const auto& file : files.first(std::min(files.size(), files_shown))) {
        out += sentence(file) + ".";
        for (std::size_t i = 0; i < file.called.size(); ++i) {
            out += (i == 0 ? " Files called so: " : ", ") + snap.files()[file.called[i]]->path;
        }
        out += "\n";
    }
    if (files.size() > files_shown) {
        out += "+" + std::to_string(files.size() - files_shown) + " more files are not either\n";
    }
    return out.empty() ? out : out + "\n";
}

std::optional<std::string> near_name(const indexer::IndexSnapshot& snap, std::string_view spec) {
    const auto nearest = indexer::nearest_symbols(snap, spec, 1);
    if (nearest.empty()) {
        return std::nullopt;
    }
    const std::string_view whole = snap.symbols().qualified_name(nearest.front());
    auto known = whole;
    std::string_view last;
    for (auto asked = spec; !asked.empty();) {
        const auto wanted = analysis::search::normalize(take_last(asked));
        last = take_last(known);
        const std::size_t slips = wanted.size() < 3 ? 0 : wanted.size() < 6 ? 1 : 2;
        if (wanted.empty() || last.empty() ||
            core::edit_distance(wanted, analysis::search::normalize(last)) > slips) {
            return std::nullopt;
        }
    }
    return last.empty() ? std::nullopt : std::optional(std::string(whole.substr(known.size())));
}

std::string unknown_words(const indexer::ExploreRanking& ranking) {
    constexpr std::size_t shown = 3;
    std::string out;
    for (std::size_t i = 0; ranking.question && i < ranking.unknown.size() && i < shown; ++i) {
        out += (i == 0 ? "; no name, path or doc comment here has " : ", ") +
               render::quote(ranking.unknown[i]);
    }
    return out;
}

std::string unmatched_terms(const indexer::IndexSnapshot& snap,
                            const indexer::ExploreRanking& ranking) {
    constexpr std::size_t shown = 3;
    std::string out;
    for (const auto& term : ranking.unmatched | std::views::take(shown)) {
        const auto near = near_name(snap, term);
        out += (out.empty() ? "; no exact match for " : ", ") + render::quote(term) +
               (near ? " (nearest: " + *near + ")" : "");
    }
    return out + (ranking.unmatched.size() > shown
                      ? " +" + std::to_string(ranking.unmatched.size() - shown) + " more"
                      : "");
}

std::string written_words(const indexer::IndexSnapshot& snap,
                          const indexer::ExploreRanking& ranking) {
    constexpr std::size_t shown = 3;
    std::string out;
    for (std::size_t i = 0; i < ranking.written.size() && i < shown; ++i) {
        const auto& at = ranking.written[i];
        out += (i == 0 ? "; no symbol is called " : ", ") + render::quote(at.what) +
               " (written at " + snap.files()[at.file]->path + ":" + std::to_string(at.line) + ")";
    }
    return out;
}

render::Frame absent_files(const indexer::IndexSnapshot& snap,
                           std::span<const indexer::AbsentFile> files, std::string head,
                           const render::Call& again, std::size_t budget) {
    render::Frame f;
    f.cap = budget;
    f.status = "not_found";
    f.summary = sentence(files.front()) +
                (files.size() == 1 ? "" : "; +" + std::to_string(files.size() - 1) + " more");
    f.body = std::move(head) + not_indexed(snap, files);
    for (const auto& file : files) {
        if (!file.called.empty()) {
            f.next.push_back(
                again.with("query", render::quote(snap.files()[file.called.front()]->path)));
            return f;
        }
    }
    f.next.push_back({"map", {}});
    return f;
}

/// The lines of `file` that an answer shows where it has no symbol to show.
static std::vector<render::LineRun> lines_shown(const indexer::ExploreRanking& ranking,
                                                std::uint32_t file) {
    constexpr std::uint32_t around = 3;
    std::vector<render::LineRun> runs{{1, indexer::whole_body_lines}};
    for (const auto& at : ranking.said) {
        if (at.file == file) {
            runs.push_back({at.line - std::min(at.line - 1, around), at.line + around});
        }
    }
    return render::merge_runs(std::move(runs));
}

render::Frame about_files(const ToolEnv& env, const indexer::ExploreRanking& ranking,
                          std::string head, std::size_t budget, std::size_t max_files) {
    const auto& snap = *env.snap;
    auto files = ranking.files;
    std::ranges::stable_partition(files, [&](std::uint32_t file) { // what is asked stands there
        return std::ranges::any_of(ranking.said, [&](const auto& at) { return at.file == file; });
    });
    render::Frame f;
    f.cap = budget;
    f.body = std::move(head) + not_read(snap, files);
    std::size_t dark = 0;
    std::size_t changed = 0; // of those shown: what it defines is known of the text indexed alone
    std::size_t unheld = 0;  // not held against the disk, so nothing is known of its text now
    std::size_t shown = 0;
    bool truncated = false;
    for (const auto file : files) {
        const auto& record = *snap.files()[file];
        if (!indexer::why_unread(record).empty()) {
            ++dark;
            continue;
        }
        if (shown == std::min(files_shown, max_files)) {
            ++unheld; // of a directory there may be thousands
            continue;
        }
        ++shown;
        const auto source = render::SourceFile::read(env.root, record);
        if (source.state() != render::SourceFile::State::fresh) {
            ++changed;
            f.body += "**`" + record.path +
                      "`** — changed on disk since indexing; not shown (settle, then explore "
                      "again)\n\n";
            continue;
        }
        const std::string block = "**`" + record.path + "`** — no symbol\n\n";
        const std::size_t room = budget - std::min(budget, f.body.size() + block.size() + 1);
        const auto runs = lines_shown(ranking, file);
        f.body +=
            block + render::fenced(source, runs, fence_language(snap, file), room / 2, truncated);
        if (const auto last = runs.back().last; last < source.line_count()) {
            f.body += "Not shown: lines " + std::to_string(last + 1) + "-" +
                      std::to_string(source.line_count()) + "\n";
        }
        f.body += "\n";
    }
    if (unheld != 0) {
        f.body += "+" + core::counted(unheld, "more file") + "\n";
    }
    if (files.size() == 1) {
        const auto& record = *snap.files()[files.front()];
        f.summary = record.path + (dark != 0 ? " was not read: " + indexer::why_unread(record)
                                   : changed != 0
                                       ? " changed on disk since it was indexed: what it defines "
                                         "now is not known"
                                       : " defines no symbol");
        return f;
    }
    std::string parts;
    const auto part = [&](std::size_t count, std::string_view one, std::string_view many) {
        if (count != 0) {
            parts.append(parts.empty() ? ": " : ", ").append(std::to_string(count));
            parts.append(count == 1 ? one : many);
        }
    };
    part(shown - changed, " defines no symbol", " define no symbol");
    part(unheld, " defined none when it was indexed", " defined none when they were indexed");
    part(dark, " was not read", " were not read");
    part(changed, " changed on disk since it was indexed",
         " changed on disk since they were indexed");
    f.summary = std::to_string(files.size()) + " files" +
                (dark == files.size()                 ? ", none of which was read"
                 : dark == 0 && changed + unheld == 0 ? ", none of which defines a symbol"
                                                      : parts);
    return f;
}

} // namespace ulsp::mcp::detail
