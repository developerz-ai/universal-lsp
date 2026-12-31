#include "mcp/tools/unreadable.hpp"

#include "engine/core/count.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <ranges>

namespace ulsp::mcp::detail {

using indexer::UnreadFile;

std::vector<UnreadFile> not_kept(std::span<const UnreadFile> paths, const Keep& keep) {
    std::vector<UnreadFile> out;
    std::ranges::copy_if(paths, std::back_inserter(out), [&](const UnreadFile& each) {
        const std::string_view path = each.path;
        return !keep.covers(path.substr(0, path.size() - (path.ends_with('/') ? 1 : 0)), 0);
    });
    return out;
}

std::string unreadable_reason(std::span<const UnreadFile> paths, std::string_view may) {
    return paths.empty() ? std::string()
                         : core::counted(paths.size(), "path") + " cannot be read, and may " +
                               std::string(may);
}

std::string unreadable_lines(std::span<const UnreadFile> paths, std::string_view may) {
    return paths.empty() ? std::string()
                         : path_lines(paths, "cannot be read, and may " + std::string(may)) +
                               "fix: make it readable, or leave it out (`exclude` under [index] in "
                               "ulsp.toml), then settle; or list it in keep\n";
}

std::string path_lines(std::span<const UnreadFile> paths, std::string_view heading) {
    constexpr std::size_t listed = 5;
    if (paths.empty()) {
        return {};
    }
    std::string out = std::string(heading) + " (" + std::to_string(paths.size()) + "):\n";
    for (const UnreadFile& each : paths | std::views::take(listed)) {
        out += "- " + each.path + ": " + each.reason + "\n";
    }
    if (paths.size() > listed) {
        out += "- +" + std::to_string(paths.size() - listed) + " more\n";
    }
    return out;
}

} // namespace ulsp::mcp::detail
