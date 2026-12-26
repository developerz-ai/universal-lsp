#include "csharp_projects.hpp"

#include "msbuild_items.hpp"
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

/// A Compile item operation applied to `state`, given whether the item names the file.
Tri apply(Tri state, const ItemOp& op, Tri names) {
    if (!op.evaluable) {
        names = Tri::maybe;
    }
    if (!op.certain) {
        names = tri_min(names, Tri::maybe);
    }
    return op.remove ? tri_min(state, tri_not(names)) : tri_max(state, names);
}

/// A document imported in place of a Directory.Build file, or perhaps: unknown content.
const MsBuildDoc* unknown() {
    static const MsBuildDoc kUnknown = [] {
        MsBuildDoc d;
        d.opaque = true;
        return d;
    }();
    return &kUnknown;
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

/// The SDK's implicit usings (`<ImplicitUsings>enable`), as the items it adds.
void add_implicit_usings(std::span<const MsBuildDoc* const, 3> docs, ItemFold& fold) {
    const auto on = property(docs, "ImplicitUsings");
    if (!on.set || (on.known && !same_name(on.value, "enable") && !same_name(on.value, "true"))) {
        return;
    }
    for (const auto& sdk : docs[1]->sdks) {
        const auto* list = implicit_usings(sdk);
        if (list == nullptr) {
            fold.act_any(ItemOp{}); // an SDK whose list is not known: any using, perhaps
            continue;
        }
        for (const auto space : *list) {
            fold.add(space, on.known ? Tri::yes : Tri::maybe);
        }
    }
}

} // namespace

bool CSharpProjects::is_config(std::string_view path) noexcept {
    const auto base = paths::basename(path);
    return is_project(path) || base == kProps || base == kTargets;
}

core::Result<bool> CSharpProjects::set(std::string_view path, std::string_view content) {
    auto xml = read_xml(content);
    auto& doc = docs_[std::string(path)];
    linked_ = false;
    if (!xml) {
        doc = MsBuildDoc{};
        doc.opaque = true;
        return core::fail(core::ConfigError{"resolve::CSharpProjects::set",
                                            std::string(path) + ": " + xml.error().what(),
                                            "fix the file; until then what it decides is "
                                            "unknown, and its extensions are candidates"});
    }
    doc = read_msbuild(xml.value());
    return true;
}

void CSharpProjects::remove(std::string_view path) {
    if (const auto it = docs_.find(path); it != docs_.end()) {
        docs_.erase(it);
        linked_ = false;
    }
}

void CSharpProjects::link_if_stale() {
    if (!linked_) {
        link();
        linked_ = true;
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
        p.docs[1] = &doc;
        if (doc.sdks.empty()) {
            projects_.push_back(std::move(p)); // the SDK imports them: none without one
            continue;
        }
        // The project's body is read after Sdk.props imports Directory.Build.props: a
        // switch set there counts only where Sdk.props is imported explicitly after it.
        const std::array<const MsBuildDoc*, 1> body{&doc};
        p.docs[0] = nearest(p.dir, kProps);
        if (property(body, "DirectoryBuildPropsPath").set ||
            (p.docs[0] != nullptr && property(body, "ImportDirectoryBuildProps").set)) {
            p.docs[0] = unknown();
        }
        // Sdk.targets imports Directory.Build.targets after both.
        const std::array<const MsBuildDoc*, 2> before{p.docs[0], &doc};
        p.docs[2] = nearest(p.dir, kTargets);
        const auto import = property(before, "ImportDirectoryBuildTargets");
        if (property(before, "DirectoryBuildTargetsPath").set ||
            (p.docs[2] != nullptr && import.set && !import.known)) {
            p.docs[2] = unknown();
        } else if (import.set && !import.value.empty() && !same_name(import.value, "true")) {
            p.docs[2] = nullptr; // `'$(ImportDirectoryBuildTargets)' == 'true'` fails
        }
        projects_.push_back(std::move(p));
    }
    index_references();
    read_kin();
}

void CSharpProjects::index_references() {
    std::map<std::string_view, std::size_t, std::less<>> by_path;
    for (std::size_t i = 0; i < projects_.size(); ++i) {
        by_path.emplace(projects_[i].path, i);
    }
    for (std::size_t i = 0; i < projects_.size(); ++i) {
        auto& p = projects_[i];
        // The projects an Include may name for certain: a literal path is one, looked up;
        // a glob only those under its fixed directories (a match in another case is
        // no certain one).
        std::vector<std::size_t> named;
        for (const auto* doc : p.docs) {
            for (const auto& op : or_none(doc).references) {
                if (op.remove || op.update || !op.certain || !op.evaluable || op.does != Tri::yes) {
                    continue; // names no project for certain
                }
                for (const auto& v : op.values) {
                    const auto joined = paths::join(p.dir, v);
                    if (!joined) {
                        continue; // above the workspace
                    }
                    const auto wild = joined->find_first_of("*?");
                    if (wild == std::string::npos) {
                        if (const auto it = by_path.find(*joined); it != by_path.end()) {
                            named.push_back(it->second);
                        }
                        continue;
                    }
                    const auto slash = joined->rfind('/', wild);
                    const auto fixed = slash == std::string::npos
                                           ? std::string_view{}
                                           : std::string_view(*joined).substr(0, slash + 1);
                    for (auto it = by_path.lower_bound(fixed);
                         it != by_path.end() && it->first.starts_with(fixed); ++it) {
                        named.push_back(it->second);
                    }
                }
            }
        }
        std::ranges::sort(named);
        named.erase(std::ranges::unique(named).begin(), named.end());
        for (const auto q : named) {
            if (q != i && references(p, projects_[q].path) == Tri::yes) {
                p.referenced.push_back(q);
            }
        }
    }
}

Tri CSharpProjects::member(std::string_view project, std::string_view file) {
    link_if_stale();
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
    auto fold = fold_one(p.docs, &MsBuildDoc::compile, file, default_item(p, file),
                         [&](std::string_view v) { return pattern_matches(p.dir, v, file); });
    return strongest(fold, [](std::string_view, bool, ItemStates::State s) { return s.exists; });
}

Tri CSharpProjects::default_item(const Project& p, std::string_view file) const {
    if (p.docs[1]->sdks.empty() || !under(p.dir, file) || paths::extension(file) != ".cs") {
        return Tri::no; // a project of no SDK compiles only what it lists
    }
    const auto rel = p.dir.empty() ? file : file.substr(p.dir.size() + 1);
    // Its own output, while $(BaseOutputPath) and $(BaseIntermediateOutputPath) are not
    // moved: DefaultItemExcludes names them, not bin/ and obj/.
    const auto first = rel.substr(0, rel.find('/'));
    const auto output = [&](std::string_view name, std::string_view property_name) {
        return first.size() < rel.size() && same_name(first, name) &&
               !property(p.docs, property_name).set;
    };
    const bool bin = output("bin", "BaseOutputPath");
    const bool obj = output("obj", "BaseIntermediateOutputPath");
    if ((bin && first == "bin") || (obj && first == "obj")) {
        return Tri::no;
    }
    Tri r = tri_min(enabled(p.docs, "EnableDefaultItems"),
                    enabled(p.docs, "EnableDefaultCompileItems"));
    if (bin || obj) {
        r = tri_min(r, Tri::maybe); // in another case: Windows excludes it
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

Tri CSharpProjects::usings(const Project& p, std::string_view space) const {
    if (std::ranges::any_of(p.docs, [](const auto* d) { return d != nullptr && d->opaque; })) {
        return Tri::maybe;
    }
    ItemFold fold;
    in_msbuild_order(
        p.docs, &MsBuildDoc::usings,
        [&](const ItemOp& op) {
            if (!op.evaluable) {
                fold.act_any(op);
                return;
            }
            const Exclusions excluded(op.excludes);
            for (const auto& v : op.values) {
                if (v.find_first_of("*?") != std::string::npos) {
                    fold.act_any(op); // a file glob to MSBuild: items of any value
                } else {
                    fold.act(op, v, tri_not(excluded.of(v)));
                }
            }
        },
        [&] { add_implicit_usings(p.docs, fold); });
    // Only now, of the items left: a plain using puts its own namespace in scope, a
    // static one (`global using static N.C;`) C's extensions, of any namespace, its
    // alias or not (which of the two the SDK writes for both is not modelled).
    return strongest(fold, [&](std::string_view value, bool exact, ItemStates::State s) {
        const auto ns = value.starts_with("global::") ? value.substr(8) : value;
        const Tri names = exact ? (ns == space ? Tri::yes : Tri::no)
                          : value.empty() || same_name(ns, space) ? Tri::maybe
                                                                  : Tri::no;
        return s.may_static ? tri_min(s.exists, Tri::maybe)
                            : tri_min(tri_min(s.exists, s.does), names);
    });
}

Tri CSharpProjects::references(const Project& p, std::string_view path) const {
    if (std::ranges::any_of(p.docs, [](const auto* d) { return d != nullptr && d->opaque; })) {
        return Tri::maybe;
    }
    auto fold = fold_one(p.docs, &MsBuildDoc::references, path, Tri::no,
                         [&](std::string_view v) { return pattern_matches(p.dir, v, path); });
    return strongest(fold, [](std::string_view, bool, ItemStates::State s) {
        return tri_min(s.exists, s.does);
    });
}

bool CSharpProjects::sees(const Project& p, std::string_view declared_in, bool internal) const {
    if (member(p, declared_in) == Tri::yes) {
        return true;
    }
    return !internal && std::ranges::any_of(p.referenced, [&](std::size_t q) {
        return member(projects_[q], declared_in) == Tri::yes;
    });
}

Tri CSharpProjects::visible(std::string_view file, std::string_view declared_in, bool internal) {
    link_if_stale();
    if (projects_.empty() || file == declared_in) {
        return Tri::yes;
    }
    bool compiled = false; // by some project for certain
    bool all = true;       // every project that may compile it sees the declaration
    for (const auto& p : projects_) {
        const auto m = member(p, file);
        if (m == Tri::no) {
            continue;
        }
        compiled = compiled || m == Tri::yes;
        all = all && sees(p, declared_in, internal);
    }
    return compiled && all ? Tri::yes : Tri::maybe;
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
                          std::span<const std::string_view> holders) {
    link_if_stale();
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
