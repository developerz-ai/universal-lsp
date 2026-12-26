// How near one C# project is to another, by the references their files write. visible() needs a
// proof that the compiler sees a definition; which of two that a name may mean is nearer needs
// less.
#include "csharp_projects.hpp"
#include "msbuild_items.hpp"
#include "paths.hpp"

#include <algorithm>
#include <optional>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

/// What stands behind the last `$(Property)` of a path, and behind each `../` there: nullopt
/// where that is no path (`$(Projects)`, `@(Items)`).
std::optional<std::string_view> tail(std::string_view value) {
    const auto close = value.rfind(')');
    if (close == std::string_view::npos || value.find("$(") == std::string_view::npos) {
        return std::nullopt;
    }
    value.remove_prefix(close + 1);
    while (value.starts_with('/') || value.starts_with("../") || value.starts_with("./")) {
        value.remove_prefix(value.find('/') + 1);
    }
    return value.empty() ? std::nullopt : std::optional(value);
}

/// The longest part of a glob without a wildcard: every path it matches has that in it.
/// Empty: `**/*.cs`, which may be any project's.
std::string_view fixed_part(std::string_view glob) {
    std::string_view longest;
    while (!glob.empty()) {
        const auto part = glob.substr(0, glob.find('/'));
        if (part.find_first_of("*?") == std::string_view::npos && part.size() > longest.size()) {
            longest = part;
        }
        glob.remove_prefix(std::min(part.size() + 1, glob.size()));
    }
    return longest;
}

std::string small(std::string_view name) {
    std::string out(name);
    std::ranges::transform(out, out.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    return out;
}

void sort_unique(std::vector<std::size_t>& projects) {
    std::ranges::sort(projects);
    projects.erase(std::ranges::unique(projects).begin(), projects.end());
}

} // namespace

/// Paths and names in any case: on Windows they are one.
void CSharpProjects::read_kin() {
    by_dir_.clear();
    includes_.clear();
    groups_.clear();
    group_.clear();
    reached_.clear();
    std::map<std::string, std::vector<std::size_t>> by_file; // `shop.csproj`, in small letters
    for (std::size_t i = 0; i < projects_.size(); ++i) {
        by_dir_[projects_[i].dir].push_back(i);
        by_file[small(paths::basename(projects_[i].path))].push_back(i);
    }
    // The project at `path`; with `anywhere` the one whose path ends so, if it is one alone.
    const auto add = [&](Project& p, std::string_view path, bool anywhere) {
        std::vector<std::size_t> found;
        for (const auto q : by_file[small(paths::basename(path))]) {
            const std::string_view whole = projects_[q].path;
            const auto above = whole.size() - std::min(whole.size(), path.size());
            if (same_name(whole.substr(above), path) &&
                (above == 0 || (anywhere && whole[above - 1] == '/'))) {
                found.push_back(q);
            }
        }
        auto& to = found.size() == 1 ? p.named : p.perhaps;
        to.insert(to.end(), found.begin(), found.end());
    };
    const auto include = [&](std::size_t project, std::string glob) {
        const auto file = paths::basename(glob);
        const bool wild = file.find_first_of("*?") != std::string_view::npos;
        includes_[wild ? std::string{} : std::string(file)].emplace_back(project, std::move(glob));
    };
    for (std::size_t i = 0; i < projects_.size(); ++i) {
        auto& p = projects_[i];
        p.vague = p.docs[1]->opaque;
        for (const auto* doc : p.docs) {
            if (doc == nullptr) {
                continue;
            }
            for (const auto& op : doc->references) {
                if (op.remove || op.update || op.does == Tri::no) {
                    continue; // `ReferenceOutputAssembly="false"`: built before, and not seen
                }
                for (const auto& v : op.values) {
                    const auto literal = msbuild_literal(v) ? paths::join(p.dir, v) : std::nullopt;
                    const auto path = literal ? std::optional<std::string_view>(*literal) : tail(v);
                    if (!path || path->find('*') != std::string_view::npos) {
                        p.vague = p.vague || !msbuild_literal(v) || literal.has_value();
                        continue; // a literal path that is no other is above the workspace
                    }
                    add(p, *path, !literal);
                }
            }
            for (const auto& name : doc->packages) {
                add(p, name + ".csproj", true);
            }
            for (const auto& op : doc->compile) {
                if (op.remove || op.update) {
                    continue;
                }
                for (const auto& v : op.values) {
                    if (msbuild_literal(v)) {
                        if (auto path = paths::join(p.dir, v)) {
                            include(i, std::move(*path));
                        }
                    } else if (const auto path = tail(v); path && !fixed_part(*path).empty()) {
                        include(i, "**/" + std::string(*path));
                    }
                }
            }
        }
        sort_unique(p.named);
        sort_unique(p.perhaps);
    }
}

Tri CSharpProjects::compiles(const Project& p, std::string_view file) const {
    const auto match = [&](std::string_view v) {
        if (msbuild_literal(v)) {
            const auto path = paths::join(p.dir, v);
            return path ? glob_matches(*path, file) : Tri::no;
        }
        const auto path = tail(v); // which of the directories of that name is it?
        return path ? tri_min(glob_matches("**/" + std::string(*path), file), Tri::maybe) : Tri::no;
    };
    auto state = Tri::no;
    in_msbuild_order(
        p.docs, &MsBuildDoc::compile,
        [&](const ItemOp& op) {
            if (op.update || (op.remove && !op.certain)) {
                return; // under a condition another build has it
            }
            const auto named = names_of(op, match);
            state = op.remove ? tri_min(state, tri_not(named)) : tri_max(state, named);
        },
        [&] { state = tri_max(state, default_item(p, file)); });
    return state;
}

std::uint32_t CSharpProjects::compiled_by(std::string_view file) {
    link_if_stale();
    std::vector<std::size_t> asked;
    for (auto dir = paths::dirname(file);; dir = paths::dirname(dir)) {
        if (const auto it = by_dir_.find(dir); it != by_dir_.end()) {
            asked = it->second;
            break;
        }
        if (dir.empty()) {
            break;
        }
    }
    for (const auto name : {std::string_view{}, paths::basename(file)}) {
        const auto ending = includes_.find(name);
        if (ending == includes_.end()) {
            continue;
        }
        for (const auto& [project, glob] : ending->second) {
            if (file.find(fixed_part(glob)) != std::string_view::npos) {
                asked.push_back(project);
            }
        }
    }
    sort_unique(asked);
    Group group;
    for (const auto project : asked) {
        const auto is = compiles(projects_[project], file);
        if (is != Tri::no) {
            (is == Tri::yes ? group.first : group.second).push_back(project);
        }
    }
    const auto next = static_cast<std::uint32_t>(groups_.size());
    const auto [it, added] = groups_.try_emplace(std::move(group), next);
    if (added) {
        group_.push_back(&it->first);
    }
    return it->second;
}

const CSharpProjects::Reached& CSharpProjects::reached(std::size_t project) {
    const auto [it, added] = reached_.try_emplace(project);
    if (!added) {
        return it->second;
    }
    auto& out = it->second.projects;
    out.resize(projects_.size(), Tri::no);
    // First all that is told, then what one reference in doubt adds.
    for (const auto as : {Tri::yes, Tri::maybe}) {
        std::vector<std::size_t> pending;
        const auto visit = [&](std::size_t q) {
            if (out[q] == Tri::no) {
                out[q] = as;
                pending.push_back(q);
            }
        };
        visit(project);
        for (std::size_t p = 0; as == Tri::maybe && p < out.size(); ++p) {
            if (out[p] == Tri::yes) {
                std::ranges::for_each(projects_[p].perhaps, visit);
            }
        }
        while (!pending.empty()) {
            const auto& p = projects_[pending.back()];
            pending.pop_back();
            std::ranges::for_each(p.named, visit);
            if (as == Tri::maybe) {
                std::ranges::for_each(p.perhaps, visit);
            }
        }
    }
    for (std::size_t q = 0; q < out.size(); ++q) {
        it->second.vague |= out[q] != Tri::no && projects_[q].vague;
    }
    return it->second;
}

CSharpProjects::Kin CSharpProjects::kin(std::uint32_t here, std::uint32_t there) {
    if (here == there) {
        return Kin::own;
    }
    const auto& [mine, mine_perhaps] = *group_.at(here);
    const auto& [theirs, theirs_perhaps] = *group_.at(there);
    if (mine.empty() || theirs.empty()) {
        return Kin::maybe;
    }
    auto best = mine_perhaps.empty() && theirs_perhaps.empty() ? Kin::none : Kin::maybe;
    for (const auto p : mine) {
        if (std::ranges::binary_search(theirs, p)) {
            return Kin::own;
        }
        const auto& [sees, vague] = reached(p);
        for (const auto q : theirs) {
            best = std::max(best, sees[q] == Tri::yes     ? Kin::linked
                                  : sees[q] == Tri::maybe ? Kin::maybe
                                                          : Kin::none);
        }
        best = best == Kin::none && vague ? Kin::maybe : best;
    }
    return best;
}

} // namespace ulsp::analysis::resolve
