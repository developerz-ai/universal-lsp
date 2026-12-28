#include "mcp/tools/impact_lists.hpp"

#include "engine/render/answers.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>
#include <functional>
#include <string_view>

namespace ulsp::mcp {
namespace {

/// A list longer than this is told by file: a hub's names each path dozens of times.
constexpr std::size_t by_file_from = 20;

} // namespace

std::string file_lines(const indexer::IndexSnapshot& snap, const indexer::Impact& im,
                       std::size_t room) {
    const std::string head = "\nfiles (" + std::to_string(im.files.size()) + "):\n";
    if (im.items.size() <= by_file_from) {
        return head + some_of(im.files, room, "", [](const std::string& path) { return path; });
    }
    std::map<std::string_view, std::size_t> dependents;
    for (const std::string& path : im.files) {
        dependents.emplace(path, 0); // a changed file may have none
    }
    for (const auto& item : im.items) {
        ++dependents[snap.files()[snap.graph().ref(item.node).file]->path];
    }
    std::vector<std::pair<std::string_view, std::size_t>> most(dependents.begin(),
                                                               dependents.end());
    std::ranges::stable_sort(most, std::greater<>{}, [](const auto& file) { return file.second; });
    return head + some_of(most, room, "", [](const auto& file) {
               return std::string(file.first) + " (" + std::to_string(file.second) + ")";
           });
}

Dependents::Dependents(const indexer::IndexSnapshot& snap, const indexer::Impact& im)
    : snap_(snap), items_(im.items), by_file_(im.items.size() > by_file_from) {
    const auto guesses = std::ranges::stable_partition(
        items_, [](const indexer::ImpactItem& item) { return !item.heuristic; });
    certain_ = items_.size() - guesses.size();
    if (by_file_) {
        // A file stands where its nearest dependent does.
        std::map<std::pair<bool, std::uint32_t>, std::size_t> place;
        for (const auto& item : items_) {
            place.try_emplace(group(item), place.size());
            ++count_[group(item)];
        }
        std::ranges::stable_sort(items_, {}, [&](const auto& item) { return place[group(item)]; });
    }
}

std::string Dependents::line(std::size_t at, std::size_t begin) const {
    const auto& item = items_[at];
    const std::string end =
        (item.heuristic ? " (uncertain)" : "") + render::whole_set(item.whole_set) + "\n";
    const std::string start = "  " + std::to_string(item.depth) + " " +
                              std::string(analysis::graph::to_string(item.via)) + "  ";
    if (!by_file_) {
        return start + detail::node_line(snap_, item.node) + end;
    }
    const auto v = indexer::view(snap_, item.node);
    const std::string head = at == begin || group(items_[at - 1]) != group(item)
                                 ? v.path + " (" + std::to_string(count_.at(group(item))) + ")\n"
                                 : "";
    return head + start +
           (v.row ? v.kind + " " + v.name + " :" + std::to_string(v.line) + " " +
                        indexer::symbol_handle(snap_, *v.row)
                  : "file") +
           end;
}

} // namespace ulsp::mcp
