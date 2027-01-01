#include "mcp/tools/explore_files.hpp"

#include "engine/core/count.hpp"
#include "engine/core/one_line.hpp"
#include "engine/index/unread_files.hpp"
#include "engine/render/source_block.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::mcp::detail {
namespace {

constexpr std::size_t files_shown = 4;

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
