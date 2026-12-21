#include "csharp_projects.hpp"

#include "paths.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

constexpr std::string_view kProps = "Directory.Build.props";
constexpr std::string_view kTargets = "Directory.Build.targets";

bool is_project(std::string_view path) {
    const auto ext = paths::extension(path);
    return same_name(ext, ".csproj");
}

bool under(std::string_view dir, std::string_view file) {
    return dir.empty() ||
           (file.size() > dir.size() && file.starts_with(dir) && file[dir.size()] == '/');
}

/// `pattern` (relative to the project's directory) against `file`.
Tri pattern_matches(std::string_view dir, std::string_view pattern, std::string_view file) {
    if (pattern.starts_with('/') || (pattern.size() > 1 && pattern[1] == ':')) {
        return Tri::maybe; // absolute: where the workspace is decides
    }
    const auto joined = paths::join(dir, pattern);
    return joined ? glob_matches(*joined, file) : Tri::no; // above the workspace: none of its files
}

/// One item operation applied to `state`, given whether the item names the thing.
Tri apply(Tri state, const ItemOp& op, Tri names) {
    if (!op.evaluable) {
        names = Tri::maybe;
    }
    if (!op.certain) {
        names = tri_min(names, Tri::maybe);
    }
    return op.remove ? tri_min(state, tri_not(names)) : tri_max(state, names);
}

/// The C# implicit usings of an SDK (`<ImplicitUsings>enable`); null for one not listed.
const std::vector<std::string_view>* implicit_usings(std::string_view sdk) {
    static const std::vector<std::string_view> kBase = {"System",
                                                        "System.Collections.Generic",
                                                        "System.IO",
                                                        "System.Linq",
                                                        "System.Net.Http",
                                                        "System.Threading",
                                                        "System.Threading.Tasks"};
    static const std::vector<std::string_view> kWorker = [] {
        auto v = kBase;
        v.insert(v.end(),
                 {"Microsoft.Extensions.Configuration", "Microsoft.Extensions.DependencyInjection",
                  "Microsoft.Extensions.Hosting", "Microsoft.Extensions.Logging"});
        return v;
    }();
    static const std::vector<std::string_view> kWeb = [] {
        auto v = kWorker;
        v.insert(v.end(), {"System.Net.Http.Json", "Microsoft.AspNetCore.Builder",
                           "Microsoft.AspNetCore.Hosting", "Microsoft.AspNetCore.Http",
                           "Microsoft.AspNetCore.Routing"});
        return v;
    }();
    if (same_name(sdk, "Microsoft.NET.Sdk")) {
        return &kBase;
    }
    if (same_name(sdk, "Microsoft.NET.Sdk.Worker")) {
        return &kWorker;
    }
    if (same_name(sdk, "Microsoft.NET.Sdk.Web")) {
        return &kWeb;
    }
    return nullptr;
}

/// What an absent document says: nothing.
const MsBuildDoc& or_none(const MsBuildDoc* doc) {
    static const MsBuildDoc kNone;
    return doc != nullptr ? *doc : kNone;
}

/// A property's final value across a project's documents, in import order.
struct Property {
    bool set = false;
    bool known = true;
    std::string value;
};

Property property(std::span<const MsBuildDoc* const> docs, std::string_view name) {
    Property out;
    for (const auto* doc : docs) {
        for (const auto& a : or_none(doc).properties) {
            if (same_name(a.name, name)) {
                out.set = true;
                out.known = a.certain && msbuild_literal(a.value);
                out.value = out.known ? a.value : std::string{};
            }
        }
    }
    return out;
}

/// An `Enable...` switch the SDK defaults to true.
Tri enabled(std::span<const MsBuildDoc* const> docs, std::string_view name) {
    const auto p = property(docs, name);
    if (!p.set) {
        return Tri::yes;
    }
    if (!p.known) {
        return Tri::maybe;
    }
    return same_name(p.value, "true") ? Tri::yes : Tri::no;
}

} // namespace

bool CSharpProjects::is_config(std::string_view path) noexcept {
    const auto base = paths::basename(path);
    return is_project(path) || base == kProps || base == kTargets;
}

core::Result<bool> CSharpProjects::set(std::string_view path, std::string_view content) {
    auto xml = read_xml(content);
    auto& doc = docs_[std::string(path)];
    if (!xml) {
        doc = MsBuildDoc{};
        doc.opaque = true;
        link();
        return core::fail(core::ConfigError{"resolve::CSharpProjects::set",
                                            std::string(path) + ": " + xml.error().what(),
                                            "fix the file; until then what it decides is "
                                            "unknown, and its extensions are candidates"});
    }
    doc = read_msbuild(xml.value());
    link();
    return true;
}

void CSharpProjects::remove(std::string_view path) {
    if (const auto it = docs_.find(path); it != docs_.end()) {
        docs_.erase(it);
        link();
    }
}

void CSharpProjects::link() {
    projects_.clear();
    const auto nearest = [&](std::string_view dir, std::string_view name) -> const MsBuildDoc* {
        while (true) {
            const auto key =
                dir.empty() ? std::string(name) : std::string(dir) + "/" + std::string(name);
            if (const auto it = docs_.find(key); it != docs_.end()) {
                return &it->second;
            }
            if (dir.empty()) {
                return nullptr;
            }
            dir = paths::dirname(dir);
        }
    };
    for (const auto& [path, doc] : docs_) {
        if (!is_project(path)) {
            continue;
        }
        Project p{.path = path, .dir = std::string(paths::dirname(path))};
        p.docs[0] = nearest(p.dir, kProps);
        p.docs[1] = &doc;
        p.docs[2] = nearest(p.dir, kTargets);
        projects_.push_back(std::move(p));
    }
}

Tri CSharpProjects::member(std::string_view project, std::string_view file) const {
    for (const auto& p : projects_) {
        if (p.path == project) {
            return member(p, file);
        }
    }
    throw core::InvariantError("resolve::CSharpProjects::member",
                               "'" + std::string(project) + "' is no project's path",
                               "ask about a .csproj that was set");
}

Tri CSharpProjects::member(const Project& p, std::string_view file) const {
    if (std::ranges::any_of(p.docs, [](const auto* d) { return d != nullptr && d->opaque; })) {
        return Tri::maybe; // an import may compile any file, or remove any
    }
    Tri state = Tri::no;
    const auto fold = [&](const MsBuildDoc* doc) {
        for (const auto& op : or_none(doc).compile) {
            Tri names = Tri::no;
            for (const auto& v : op.values) {
                names = tri_max(names, pattern_matches(p.dir, v, file));
            }
            for (const auto& x : op.excludes) {
                names = tri_min(names, tri_not(pattern_matches(p.dir, x, file)));
            }
            state = apply(state, op, names);
        }
    };
    fold(p.docs[0]);
    state = tri_max(state, default_item(p, file));
    fold(p.docs[1]);
    fold(p.docs[2]);
    return state;
}

Tri CSharpProjects::default_item(const Project& p, std::string_view file) const {
    if (p.docs[1]->sdks.empty() || !under(p.dir, file) || paths::extension(file) != ".cs") {
        return Tri::no; // a project of no SDK compiles only what it lists
    }
    const auto rel = p.dir.empty() ? file : file.substr(p.dir.size() + 1);
    const auto first = rel.substr(0, rel.find('/'));
    if (first.size() < rel.size() && (first == "bin" || first == "obj")) {
        return Tri::no; // its own output: $(BaseOutputPath), $(BaseIntermediateOutputPath)
    }
    Tri r = tri_min(enabled(p.docs, "EnableDefaultItems"),
                    enabled(p.docs, "EnableDefaultCompileItems"));
    if (first.size() < rel.size() && (same_name(first, "bin") || same_name(first, "obj"))) {
        r = tri_min(r, Tri::maybe); // Windows excludes it in any case
    }
    // What moves the default globs, not modelled.
    for (const auto* name : {"BaseOutputPath", "BaseIntermediateOutputPath",
                             "DefaultLanguageSourceExtension", "DefaultExcludesInProjectFolder"}) {
        if (property(p.docs, name).set) {
            r = tri_min(r, Tri::maybe);
        }
    }
    // `$(DefaultItemExcludes);more/**`: more excluded; any other value is not read.
    constexpr std::string_view kMore = "$(DefaultItemExcludes);";
    for (const auto* doc : p.docs) {
        for (const auto& a : or_none(doc).properties) {
            if (!same_name(a.name, "DefaultItemExcludes")) {
                continue;
            }
            if (!a.value.starts_with(kMore) || !msbuild_literal(a.value.substr(kMore.size()))) {
                r = tri_min(r, Tri::maybe);
                continue;
            }
            ItemOp op;
            op.remove = true;
            op.certain = a.certain;
            Tri names = Tri::no;
            for (const auto& one : msbuild_list(a.value.substr(kMore.size()))) {
                names = tri_max(names, pattern_matches(p.dir, one, file));
            }
            r = apply(r, op, names);
        }
    }
    // `**/.*/**` is a default exclude of some SDK versions only: a file in a hidden
    // folder is not known to be compiled.
    for (auto rest = rel; rest.find('/') != std::string_view::npos;
         rest = rest.substr(rest.find('/') + 1)) {
        if (rest.starts_with('.')) {
            r = tri_min(r, Tri::maybe);
        }
    }
    return r;
}

Tri CSharpProjects::implicit_using(const Project& p, std::string_view space) const {
    const auto on = property(p.docs, "ImplicitUsings");
    if (!on.set || (on.known && !same_name(on.value, "enable") && !same_name(on.value, "true"))) {
        return Tri::no;
    }
    Tri listed = Tri::no;
    for (const auto& sdk : p.docs[1]->sdks) {
        const auto* list = implicit_usings(sdk);
        listed = tri_max(listed, list == nullptr                                  ? Tri::maybe
                                 : std::ranges::find(*list, space) != list->end() ? Tri::yes
                                                                                  : Tri::no);
    }
    return tri_min(on.known ? Tri::yes : Tri::maybe, listed);
}

Tri CSharpProjects::usings(const Project& p, std::string_view space) const {
    if (std::ranges::any_of(p.docs, [](const auto* d) { return d != nullptr && d->opaque; })) {
        return Tri::maybe;
    }
    Tri state = Tri::no;
    const auto fold = [&](const MsBuildDoc* doc) {
        for (const auto& op : or_none(doc).usings) {
            const bool names = std::ranges::any_of(op.values, [&](std::string_view v) {
                return (v.starts_with("global::") ? v.substr(8) : v) == space;
            });
            state = apply(state, op, names ? Tri::yes : Tri::no);
        }
    };
    fold(p.docs[0]);
    state = tri_max(state, implicit_using(p, space));
    fold(p.docs[1]);
    fold(p.docs[2]);
    return state;
}

Tri CSharpProjects::scope_in(const Project& p, std::string_view space,
                             std::span<const std::string_view> holders) const {
    Tri r = usings(p, space);
    for (std::size_t i = 0; i < holders.size() && r != Tri::yes; ++i) {
        r = tri_max(r, member(p, holders[i]));
    }
    return r;
}

Tri CSharpProjects::scope(std::string_view file, std::string_view space,
                          std::span<const std::string_view> holders) const {
    const Tri anywhere = holders.empty() ? Tri::no : Tri::maybe;
    if (projects_.empty()) {
        return anywhere;
    }
    bool compiled = false; // by some project for certain
    bool all_yes = true;
    bool all_no = true;
    for (const auto& p : projects_) {
        const auto m = member(p, file);
        if (m == Tri::no) {
            continue;
        }
        compiled = compiled || m == Tri::yes;
        const auto s = scope_in(p, space, holders);
        all_yes = all_yes && s == Tri::yes;
        all_no = all_no && s == Tri::no;
    }
    if (!compiled) {
        // Compiled by no project known: a using anywhere may be the one that holds here.
        Tri r = anywhere;
        for (const auto& p : projects_) {
            r = tri_max(r, tri_min(usings(p, space), Tri::maybe));
        }
        return r;
    }
    return all_yes ? Tri::yes : all_no ? Tri::no : Tri::maybe;
}

} // namespace ulsp::analysis::resolve
