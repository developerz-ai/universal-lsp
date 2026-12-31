// Which files a tsconfig takes together: its `files`, its `include` without its `exclude`. What one
// of them declares for all of them (`declare global`) the files of another project do not see.
// And how they write a path.
#include "analysis/resolve/project_config.hpp"
#include "paths.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

constexpr std::string_view kAnyDepth = "**";
/// Configs that extend each other, no more than anybody writes: they may go round.
constexpr int kDeepestExtends = 8;

std::vector<std::string_view> segments(std::string_view path) {
    std::vector<std::string_view> out;
    while (!path.empty()) {
        const auto end = std::min(path.find('/'), path.size());
        out.push_back(path.substr(0, end));
        path.remove_prefix(std::min(end + 1, path.size()));
    }
    return out;
}

/// Goes through `all` by `pattern`, where `any(p)` stands for a run of whatever and `one(p, a)`
/// says whether they are alike: past each run by the first way that fits, so never twice through
/// both.
template <class Any, class One>
bool runs_through(std::size_t pattern, std::size_t all, bool prefix, Any&& any, One&& one) {
    constexpr auto none = std::string_view::npos;
    std::size_t p = 0;
    std::size_t a = 0;
    std::size_t run = none;
    std::size_t from = 0;
    while (a < all) {
        if (p < pattern && any(p)) {
            run = p++;
            from = a;
        } else if (p < pattern && one(p, a)) {
            ++p;
            ++a;
            if (prefix && p == pattern) {
                return true;
            }
        } else if (run != none) {
            p = run + 1;
            a = ++from;
        } else {
            return false;
        }
    }
    while (p < pattern && any(p)) {
        ++p;
    }
    return p == pattern;
}

bool like(std::string_view pattern, std::string_view segment) {
    return runs_through(
        pattern.size(), segment.size(), false, [&](std::size_t p) { return pattern[p] == '*'; },
        [&](std::size_t p, std::size_t a) {
            return pattern[p] == '?' || pattern[p] == segment[a];
        });
}

/// Whether `file` is one that `pattern` says, both from the workspace's root; `below`: or in a
/// directory that it says.
bool says(std::string_view pattern, std::string_view file, bool below) {
    const auto parts = segments(pattern);
    const auto path = segments(file);
    return parts.empty() ||
           runs_through(
               parts.size(), path.size(), below,
               [&](std::size_t p) { return parts[p] == kAnyDepth; },
               [&](std::size_t p, std::size_t a) { return like(parts[p], path[a]); });
}

/// `src` and `./typings` say a directory, with all that is in it; `src/*` and `a.ts` do not.
bool names_directory(std::string_view pattern) {
    const auto last = paths::basename(pattern);
    return last.find_first_of("*?") == std::string_view::npos &&
           (last.find('.') == std::string_view::npos || last.rfind('.') == 0);
}

} // namespace

bool ProjectConfig::takes(std::string_view dir, std::string_view file) const {
    using Paths = std::optional<std::vector<std::string>>;
    const auto said = [&](Paths TsConfig::*list) -> const std::vector<std::string>* {
        auto at = tsconfigs_.find(dir);
        for (int depth = 0; depth < kDeepestExtends && at != tsconfigs_.end(); ++depth) {
            if (const auto& own = at->second.*list) {
                return &*own;
            }
            if (at->second.extends.empty()) {
                break;
            }
            at = tsconfigs_.find(paths::dirname(at->second.extends));
        }
        return nullptr;
    };
    const auto* files = said(&TsConfig::files);
    if (files != nullptr && std::ranges::find(*files, file) != files->end()) {
        return true; // whatever is excluded
    }
    const auto* include = said(&TsConfig::include);
    const bool in = include == nullptr
                        ? files == nullptr && paths::within(file, dir)
                        : std::ranges::any_of(*include, [&](std::string_view pattern) {
                              return says(pattern, file, names_directory(pattern));
                          });
    const auto* exclude = said(&TsConfig::exclude);
    return in && (exclude == nullptr || std::ranges::none_of(*exclude, [&](std::string_view each) {
                      return says(each, file, true);
                  }));
}

std::optional<std::string_view> ProjectConfig::project_of(std::string_view file) const {
    std::optional<std::string_view> nearest;
    for (auto dir = paths::dirname(file);; dir = paths::dirname(dir)) {
        if (tsconfigs_.contains(dir)) {
            if (takes(dir, file)) {
                return dir;
            }
            nearest = nearest ? nearest : dir;
        }
        if (dir.empty()) {
            return nearest;
        }
    }
}

bool ProjectConfig::one_project(std::string_view file, std::string_view other) const {
    if (const auto project = project_of(file)) {
        return takes(*project, other);
    }
    return !project_of(other) && package_around(file) == package_around(other);
}

bool ProjectConfig::takes_whole_paths(std::string_view file) const {
    std::string_view dir = paths::dirname(file);
    auto at = tsconfigs_.find(dir);
    while (at == tsconfigs_.end() && !dir.empty()) {
        dir = paths::dirname(dir);
        at = tsconfigs_.find(dir);
    }
    std::optional<bool> by_module;
    for (int depth = 0; depth < kDeepestExtends && at != tsconfigs_.end(); ++depth) {
        const auto& said = at->second;
        if (said.whole_paths) {
            return *said.whole_paths;
        }
        by_module = by_module ? by_module : said.whole_by_module;
        if (said.extends.empty()) {
            break;
        }
        at = tsconfigs_.find(paths::dirname(said.extends));
    }
    return by_module.value_or(false);
}

} // namespace ulsp::analysis::resolve
