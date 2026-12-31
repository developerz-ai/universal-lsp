#include "mcp/tools/explore_files.hpp"

#include "engine/core/one_line.hpp"
#include "engine/index/unread_files.hpp"
#include "engine/render/source_block.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>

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

render::Frame about_files(const ToolEnv& env, std::span<const std::uint32_t> files,
                          std::string head, std::size_t budget) {
    const auto& snap = *env.snap;
    const auto path = [&](std::uint32_t file) { return snap.files()[file]->path; };
    render::Frame f;
    f.cap = budget;
    const std::string unread = not_read(snap, files);
    if (files.size() == 1) {
        f.summary = path(files.front()) +
                    (unread.empty()
                         ? " defines no symbol"
                         : " was not read: " + indexer::why_unread(*snap.files()[files.front()]));
    } else {
        const auto dark = static_cast<std::size_t>(std::ranges::count_if(
            files, [&](auto file) { return !indexer::why_unread(*snap.files()[file]).empty(); }));
        const auto read = files.size() - dark; // of these alone it is known what they define
        f.summary =
            std::to_string(files.size()) + " files" +
            (dark == 0   ? ", none of which defines a symbol"
             : read == 0 ? ", none of which was read"
                         : ": " + std::to_string(read) +
                               (read == 1 ? " defines no symbol, " : " define no symbol, ") +
                               std::to_string(dark) + (dark == 1 ? " was" : " were") + " not read");
    }
    f.body = std::move(head) + unread;
    std::size_t shown = 0;
    bool truncated = false;
    for (const auto file : files) {
        const auto& record = *snap.files()[file];
        if (!indexer::why_unread(record).empty() || shown++ >= files_shown) {
            continue;
        }
        const auto source = render::SourceFile::read(env.root, record);
        const std::string block = "**`" + record.path + "`** — no symbol\n\n";
        const std::size_t room = budget - std::min(budget, f.body.size() + block.size() + 1);
        f.body += block;
        f.body += source.state() == render::SourceFile::State::fresh
                      ? render::fenced(source, {{1, indexer::whole_body_lines}},
                                       fence_language(snap, file), room / 2, truncated)
                      : "changed on disk since indexing; not shown (settle, then explore again)\n";
        f.body += "\n";
    }
    if (shown > files_shown) {
        f.body += "+" + std::to_string(shown - files_shown) + " more files without a symbol\n";
    }
    return f;
}

} // namespace ulsp::mcp::detail
