#include "mcp/tools/explore_files.hpp"

#include "engine/index/unread_files.hpp"
#include "engine/render/source_block.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>
#include <ranges>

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
        f.summary = std::to_string(files.size()) + " files, none of which defines a symbol";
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
