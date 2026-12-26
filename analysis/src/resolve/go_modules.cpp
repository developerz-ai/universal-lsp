#include "go_modules.hpp"

#include "paths.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

constexpr std::string_view kWork = "go.work";

/// The words of a line, its `// comment` left out and its quotes taken off.
std::vector<std::string_view> words(std::string_view line) {
    constexpr std::string_view blank = " \t\r";
    std::vector<std::string_view> out;
    for (auto at = line.find_first_not_of(blank); at != std::string_view::npos;
         at = line.find_first_not_of(blank, at)) {
        const auto end = std::min(line.find_first_of(blank, at), line.size());
        auto word = line.substr(at, end - at);
        at = end;
        if (word.starts_with("//")) {
            break;
        }
        if (word.size() > 1 && (word.front() == '"' || word.front() == '`') &&
            word.back() == word.front()) {
            word = word.substr(1, word.size() - 2);
        }
        out.push_back(word);
    }
    return out;
}

/// `fn(directive, its words)` for each `directive a b` and each line of a `directive ( ... )`.
template <class Fn>
void each_directive(std::string_view text, const Fn& fn) {
    std::string_view block;
    while (!text.empty()) {
        const auto end = std::min(text.find('\n'), text.size());
        auto line = words(text.substr(0, end));
        text.remove_prefix(std::min(end + 1, text.size()));
        if (line.empty()) {
            continue;
        }
        if (line.front() == ")") {
            block = {};
        } else if (!block.empty()) {
            fn(block, line);
        } else if (line.size() == 2 && line.back() == "(") {
            block = line.front();
        } else {
            const auto directive = line.front();
            line.erase(line.begin());
            fn(directive, line);
        }
    }
}

/// `old v1.2.3 => ./dir`, written in a file of `dir`.
std::optional<GoReplace> replace_of(std::string_view dir,
                                    const std::vector<std::string_view>& line) {
    const auto arrow = std::ranges::find(line, "=>");
    if (arrow == line.begin() || arrow == line.end() || arrow + 1 == line.end()) {
        return std::nullopt;
    }
    GoReplace out{.path = std::string(line.front()), .dir = std::nullopt};
    // Go takes for a path what starts so, and all else for a module's.
    const auto to = *(arrow + 1);
    if (to == "." || to == ".." || to.starts_with("./") || to.starts_with("../")) {
        out.dir = paths::join(dir, to);
    }
    return out;
}

const GoReplace* replaced(const std::vector<GoReplace>& replaces, std::string_view path) {
    const auto it = std::ranges::find(replaces, path, &GoReplace::path);
    return it == replaces.end() ? nullptr : &*it;
}

/// The entry of `held` for the nearest directory at or above `file`'s; null when none is.
template <class Map>
const typename Map::value_type* around(const Map& held, std::string_view file) {
    for (auto dir = paths::dirname(file);; dir = paths::dirname(dir)) {
        if (const auto it = held.find(dir); it != held.end()) {
            return &*it;
        }
        if (dir.empty()) {
            return nullptr;
        }
    }
}

} // namespace

bool GoModules::is_config(std::string_view path) noexcept {
    const auto base = paths::basename(path);
    return base == "go.mod" || base == kWork;
}

core::Result<bool> GoModules::set(std::string_view path, std::string_view content) {
    const std::string dir(paths::dirname(path));
    std::string module;
    std::vector<GoReplace> replaces;
    std::vector<std::string> uses;
    each_directive(content, [&](std::string_view directive, const auto& line) {
        if (line.empty()) {
            return;
        }
        if (directive == "module") {
            module = line.front();
        } else if (directive == "use") {
            if (auto used = paths::join(dir, line.front())) {
                uses.push_back(std::move(*used));
            }
        } else if (directive == "replace") {
            if (auto replace = replace_of(dir, line)) {
                replaces.push_back(std::move(*replace));
            }
        }
    });
    if (paths::basename(path) == kWork) {
        Work next{.uses = std::move(uses), .replaces = std::move(replaces)};
        const auto [held, added] = works_.try_emplace(dir);
        const bool changed = added || held->second != next;
        held->second = std::move(next);
        return changed;
    }
    Module next{.path = std::move(module), .replaces = std::move(replaces)};
    if (const auto held = modules_.find(dir); held != modules_.end() && held->second == next) {
        return false;
    }
    remove(path);
    if (next.path.empty()) {
        return core::fail(core::ConfigError{"resolve::GoModules::set",
                                            std::string(path) + ": no `module` line",
                                            "fix the file; until then it steers no import"});
    }
    by_path_[next.path].push_back(dir);
    modules_.emplace(dir, std::move(next));
    return true;
}

void GoModules::remove(std::string_view path) {
    const auto dir = paths::dirname(path);
    if (paths::basename(path) == kWork) {
        if (const auto it = works_.find(dir); it != works_.end()) {
            works_.erase(it);
        }
        return;
    }
    const auto it = modules_.find(dir);
    if (it == modules_.end()) {
        return;
    }
    const auto named = by_path_.find(it->second.path);
    std::erase(named->second, dir);
    if (named->second.empty()) {
        by_path_.erase(named);
    }
    modules_.erase(it);
}

std::optional<std::string_view> GoModules::module_dir(std::string_view path,
                                                      const Work* work) const {
    const auto it = by_path_.find(path);
    if (it == by_path_.end()) {
        return std::nullopt;
    }
    if (it->second.size() == 1) {
        return it->second.front();
    }
    std::optional<std::string_view> used;
    for (const auto& dir : it->second) {
        if (work != nullptr && std::ranges::find(work->uses, dir) != work->uses.end()) {
            used = dir; // Go refuses a go.work that uses two of one path
        }
    }
    return used;
}

std::optional<std::string> GoModules::package_dir(std::string_view importer,
                                                  std::string_view spec) const {
    const auto* const own_at = around(modules_, importer);
    const auto* const own = own_at == nullptr ? nullptr : &own_at->second;
    const auto* const work_at = around(works_, importer);
    const auto* const work = work_at == nullptr ? nullptr : &work_at->second;
    for (auto path = spec; !path.empty(); path = paths::dirname(path)) {
        const auto below = [&](std::string_view dir) {
            return paths::join(dir, spec.substr(std::min(path.size() + 1, spec.size())));
        };
        if (own != nullptr && path == own->path) {
            return below(own_at->first);
        }
        const auto* by = work == nullptr ? nullptr : replaced(work->replaces, path);
        if (by == nullptr && own != nullptr) {
            by = replaced(own->replaces, path);
        }
        if (by != nullptr) {
            return by->dir ? below(*by->dir) : std::nullopt;
        }
        if (by_path_.contains(path)) {
            const auto dir = module_dir(path, work);
            return dir ? below(*dir) : std::nullopt;
        }
    }
    return std::nullopt;
}

} // namespace ulsp::analysis::resolve
