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

const TsConfig* ProjectConfig::config_in(std::string_view dir) const {
    const auto at = tsconfigs_.find(dir);
    if (at == tsconfigs_.end()) {
        return nullptr;
    }
    const auto& here = at->second.ts ? at->second.ts : at->second.js;
    return here ? &*here : nullptr;
}

const TsConfig* ProjectConfig::config_of(std::string_view file) const {
    const auto project = project_of(file);
    return project ? config_in(*project) : nullptr;
}

const TsConfig* ProjectConfig::extended_by(const TsConfig& config) const {
    const auto base = paths::basename(config.extends);
    if (base != "tsconfig.json" && base != kJsConfig) {
        const auto local = inherited_.find(config.extends);
        return local == inherited_.end() ? nullptr : &local->second;
    }
    const auto at =
        config.extends.empty() ? tsconfigs_.end() : tsconfigs_.find(paths::dirname(config.extends));
    if (at == tsconfigs_.end()) {
        return nullptr;
    }
    const bool js = paths::basename(config.extends) == kJsConfig;
    const auto& named = js ? at->second.js : at->second.ts;
    return named ? &*named : nullptr;
}

bool ProjectConfig::takes(std::string_view dir, std::string_view file) const {
    using Paths = std::optional<std::vector<std::string>>;
    const auto said = [&](Paths TsConfig::*list) -> const std::vector<std::string>* {
        const auto* config = config_in(dir);
        for (int depth = 0; depth < kDeepestExtends && config != nullptr; ++depth) {
            if (const auto& own = config->*list) {
                return &*own;
            }
            config = extended_by(*config);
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
    const auto left_out = [&](const std::vector<std::string>* list) {
        return list != nullptr && std::ranges::any_of(*list, [&](std::string_view each) {
                   return says(each, file, true);
               });
    };
    if (const auto* exclude = said(&TsConfig::exclude)) {
        return in && !left_out(exclude);
    }
    return in && !left_out(said(&TsConfig::out_dir)) && !left_out(said(&TsConfig::declaration_dir));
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
    std::optional<bool> by_module;
    const auto* config = config_of(file);
    for (int depth = 0; depth < kDeepestExtends && config != nullptr; ++depth) {
        if (config->whole_paths) {
            return *config->whole_paths;
        }
        by_module = by_module ? by_module : config->whole_by_module;
        config = extended_by(*config);
    }
    return by_module.value_or(false);
}

} // namespace ulsp::analysis::resolve
