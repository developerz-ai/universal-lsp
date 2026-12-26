// How near one C# project is to another, by the references their files write. visible() needs a
// proof that the compiler sees a definition; which of two that a name may mean is nearer needs
// less.
#include "csharp_projects.hpp"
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

} // namespace

/// Paths and names in any case: on Windows they are one.
void CSharpProjects::read_kin() {
    by_dir_.clear();
    includes_.clear();
    groups_.clear();
    reached_.clear();
    std::map<std::string, std::vector<std::size_t>> by_file; // `shop.csproj`, in small letters
    for (std::size_t i = 0; i < projects_.size(); ++i) {
        by_dir_[projects_[i].dir].push_back(i);
        by_file[small(paths::basename(projects_[i].path))].push_back(i);
    }
    // The projects at `path`, or with `anywhere` those whose path ends so.
    const auto add = [&](Project& p, std::string_view path, bool anywhere) {
        for (const auto q : by_file[small(paths::basename(path))]) {
            const std::string_view whole = projects_[q].path;
            const auto above = whole.size() - std::min(whole.size(), path.size());
            if (same_name(whole.substr(above), path) &&
                (above == 0 || (anywhere && whole[above - 1] == '/'))) {
                p.named.push_back(q);
            }
        }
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
                if (op.remove || op.update) {
                    continue;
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
        std::ranges::sort(p.named);
        p.named.erase(std::ranges::unique(p.named).begin(), p.named.end());
    }
}

std::uint32_t CSharpProjects::compiled_by(std::string_view file) {
    link_if_stale();
    std::vector<std::size_t> out;
    for (auto dir = paths::dirname(file);; dir = paths::dirname(dir)) {
        if (const auto it = by_dir_.find(dir); it != by_dir_.end()) {
            out = it->second;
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
            if (file.find(fixed_part(glob)) != std::string_view::npos &&
                glob_matches(glob, file) != Tri::no) {
                out.push_back(project);
            }
        }
    }
    std::ranges::sort(out);
    out.erase(std::ranges::unique(out).begin(), out.end());
    const auto next = static_cast<std::uint32_t>(groups_.size());
    return groups_.try_emplace(std::move(out), next).first->second;
}

const std::vector<bool>& CSharpProjects::reached(std::size_t project) {
    const auto [it, added] = reached_.try_emplace(project);
    if (added) {
        it->second.resize(projects_.size());
        it->second[project] = true;
        std::vector<std::size_t> pending{project};
        while (!pending.empty()) {
            const auto p = pending.back();
            pending.pop_back();
            for (const auto q : projects_[p].named) {
                if (!it->second[q]) {
                    it->second[q] = true;
                    pending.push_back(q);
                }
            }
        }
    }
    return it->second;
}

CSharpProjects::Kin CSharpProjects::kin(std::uint32_t here, std::uint32_t there) {
    if (here == there) {
        return Kin::own;
    }
    const auto of = [&](std::uint32_t group) -> const std::vector<std::size_t>& {
        return std::ranges::find(groups_, group, &decltype(groups_)::value_type::second)->first;
    };
    const auto& mine = of(here);
    const auto& theirs = of(there);
    if (mine.empty() || theirs.empty()) {
        return Kin::maybe;
    }
    auto best = Kin::none;
    for (const auto p : mine) {
        if (std::ranges::binary_search(theirs, p)) {
            return Kin::own;
        }
        const auto& sees = reached(p);
        if (std::ranges::any_of(theirs, [&](std::size_t q) { return sees[q]; })) {
            best = Kin::linked;
        }
        for (std::size_t q = 0; best == Kin::none && q < sees.size(); ++q) {
            best = sees[q] && projects_[q].vague ? Kin::maybe : best;
        }
    }
    return best;
}

} // namespace ulsp::analysis::resolve
