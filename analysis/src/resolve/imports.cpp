#include "imports.hpp"

#include "analysis/parse/language_registry.hpp"
#include "analysis/resolve/facts_source.hpp"
#include "engine/core/error.hpp"
#include "lookup.hpp"
#include "paths.hpp"

#include <algorithm>
#include <array>

namespace ulsp::analysis::resolve {
namespace {

Outcome static_import_outcome(std::vector<SymRef> members, bool external, Outcome::Kind missing) {
    auto result = Outcome::of(std::move(members), graph::Provenance::resolved);
    if (result.kind == Outcome::Kind::none) {
        result.kind = external ? Outcome::Kind::external : missing;
    } else if (external && result.certain()) {
        result.kind = Outcome::Kind::candidates;
        result.provenance = graph::Provenance::heuristic;
    }
    return result;
}

void add_if(const FileSet& files, std::string_view path, std::vector<FileId>& out) {
    if (const auto id = files.find(path); id && std::ranges::find(out, *id) == out.end()) {
        out.push_back(*id);
    }
}

std::string dotted_to_path(std::string_view dotted) {
    std::string out(dotted);
    std::ranges::replace(out, '.', '/');
    return out;
}

ImportResolution resolve_python(const ImportRequest& r, const FileSet& files) {
    ImportResolution out;
    std::string_view spec = r.spec;
    out.wildcard = std::ranges::find(r.bound, "*") != r.bound.end();
    std::vector<std::string> bases;
    if (spec.starts_with('.')) {
        std::string_view dir = paths::dirname(r.importer);
        std::size_t dots = 0;
        while (dots < spec.size() && spec[dots] == '.') {
            ++dots;
        }
        for (std::size_t up = 1; up < dots; ++up) {
            if (dir.empty()) {
                out.external = true;
                return out;
            }
            dir = paths::dirname(dir);
        }
        if (auto b = paths::join(dir, dotted_to_path(spec.substr(dots)))) {
            bases.push_back(std::move(*b));
        }
    } else {
        // sys.path roots: the importer's own directory, the workspace root, src/.
        for (const std::string_view root :
             {paths::dirname(r.importer), std::string_view{}, std::string_view{"src"}}) {
            if (auto b = paths::join(root, dotted_to_path(spec))) {
                bases.push_back(std::move(*b));
            }
        }
    }
    for (const auto& base : bases) {
        const auto before = out.targets.size();
        add_if(files, base + ".py", out.targets);
        add_if(files, base + "/__init__.py", out.targets);
        for (const auto name : r.bound) {
            add_if(files, (base.empty() ? "" : base + "/") + std::string(name) + ".py",
                   out.targets);
        }
        if (out.targets.size() != before) {
            break; // first root that has the module wins, as on sys.path
        }
    }
    out.external = out.targets.empty();
    return out;
}

std::string with_slashes(std::string_view spec, std::string_view separator) {
    std::string out;
    for (std::size_t i = 0; i < spec.size();) {
        if (!separator.empty() && spec.substr(i).starts_with(separator)) {
            out += '/';
            i += separator.size();
        } else {
            out += spec[i++];
        }
    }
    return out;
}

// A plugin's `imports.resolvers`, in order (docs/plugins/schema.md): the first
// root of the first resolver with an existing candidate wins, with every
// candidate that exists under it.
ImportResolution resolve_with_rules(const ImportRequest& r, const FileSet& files,
                                    const plugin::ImportRules& rules) {
    ImportResolution out;
    out.wildcard = rules.wildcard;
    for (const auto& resolver : rules.resolvers) {
        if (resolver.kind == plugin::ResolverKind::callback) {
            throw core::InvariantError(
                "resolve::resolve_import",
                "language '" + std::string(r.language) + "' has a callback import resolver",
                "resolution runs no Lua yet; declare relative/rooted/module resolvers");
        }
        const auto rel = with_slashes(r.spec, resolver.separator);
        std::vector<std::string_view> roots;
        if (resolver.kind == plugin::ResolverKind::relative) {
            roots.push_back(paths::dirname(r.importer));
        } else {
            for (const std::string_view root : resolver.roots) {
                roots.push_back(root.ends_with('/') ? root.substr(0, root.size() - 1) : root);
            }
        }
        for (const auto root : roots) {
            const auto joined = paths::join(root, rel);
            if (!joined) {
                continue; // climbs above the workspace root
            }
            const std::string& base = *joined;
            if (resolver.suffixes.empty()) {
                add_if(files, base, out.targets);
            }
            for (const auto& suffix : resolver.suffixes) {
                add_if(files, base.ends_with(suffix) ? base : base + suffix, out.targets);
            }
            if (!out.targets.empty()) {
                return out;
            }
        }
    }
    out.external = true;
    return out;
}

std::string underscore(std::string_view camel) {
    std::string out;
    for (std::size_t i = 0; i < camel.size(); ++i) {
        const char c = camel[i];
        if (c >= 'A' && c <= 'Z') {
            const bool after_lower = i > 0 && camel[i - 1] >= 'a' && camel[i - 1] <= 'z';
            const bool acronym_end = i > 0 && i + 1 < camel.size() && camel[i - 1] >= 'A' &&
                                     camel[i - 1] <= 'Z' && camel[i + 1] >= 'a' &&
                                     camel[i + 1] <= 'z';
            if (after_lower || acronym_end) {
                out += '_';
            }
            out += static_cast<char>(c - 'A' + 'a');
        } else {
            out += c;
        }
    }
    return out;
}

} // namespace

ImportResolution resolve_import(const ImportRequest& request, Workspace& ws) {
    const auto& files = ws.files;
    const auto& config = ws.config;
    const auto lang = request.language;
    const auto* language = parse::LanguageRegistry::builtin().find(lang);
    const auto native = [&](auto&& resolve) {
        // One source per language: a plugin table resolution would ignore is a bug.
        if (language != nullptr && !language->spec().imports.resolvers.empty()) {
            throw core::InvariantError(
                "resolve::resolve_import",
                "plugin for '" + std::string(lang) +
                    "' declares imports.resolvers, but the language resolves natively",
                "remove imports.resolvers from plugins/" + std::string(lang) + "/plugin.lua");
        }
        return resolve();
    };
    if (lang == "typescript" || lang == "tsx" || lang == "javascript") {
        return native([&] { return detail::resolve_js(request, files, config); });
    }
    if (lang == "python") {
        return native([&] { return resolve_python(request, files); });
    }
    if (lang == "rust") {
        return native([&] { return detail::resolve_rust(request, files); });
    }
    if (lang == "go") {
        return native([&] { return detail::resolve_go(request, files, config); });
    }
    if (lang == "java" || lang == "kotlin") {
        return native([&] { return detail::resolve_jvm(request, ws); });
    }
    if (lang == "c" || lang == "cpp") {
        return native([&] { return detail::resolve_c(request, files, config); });
    }
    if (lang == "php" && !request.bound.empty()) {
        // `use A\B\C` (or `use Foo`) binds a name: a class, found through
        // composer's PSR-4 rules only. A require binds none: a path, the
        // plugin's resolvers only.
        return detail::resolve_psr4(request, files, config);
    }
    if (language == nullptr) {
        return {.targets = {},
                .external = true,
                .wildcard = false,
                .original = {},
                .implicit_binding = {}};
    }
    return resolve_with_rules(request, files, language->spec().imports);
}

void detail::watch_import(Workspace& ws, std::string_view language, std::string_view spec,
                          ImportResolution& imp, FlatSet<Sid>& consulted) {
    if ((language == "kotlin" || language == "java") && imp.wildcard) {
        auto owner = spec.substr(0, spec.size() - 2);
        if (owner.starts_with("static ")) {
            owner.remove_prefix(7);
        } else {
            consulted.insert(ws.strings.intern(owner));
        }
        consulted.insert(ws.strings.intern(owner.substr(owner.rfind('.') + 1)));
    }
    if (language == "java" && spec.starts_with("static ") && !imp.wildcard) {
        const auto owner = spec.substr(7, spec.rfind('.') - 7);
        consulted.insert(ws.strings.intern(owner.substr(owner.rfind('.') + 1)));
    }
    if (imp.declaring_only) {
        const auto declared = ws.strings.intern(imp.original);
        // A declaration added to a candidate invalidates even an import
        // that currently has no matching target.
        consulted.insert(declared);
        if (language == "csharp") {
            return;
        }
        std::erase_if(imp.targets, [&](FileId t) {
            const auto& target = ws.records[t];
            return std::ranges::none_of(target.by_name.find(declared), [&](std::uint32_t row) {
                return (!spec.starts_with("static ") || target.is_static(row)) &&
                       (language != "php" ||
                        accepts(extract::RefContext::type, target.surface().defs.kind[row])) &&
                       target.declares_import(spec, row);
            });
        });
    }
}

void index_namespace_import_scopes(FileRecord& record) {
    if (!uses_scoped_namespace_imports(record.language)) {
        return;
    }
    const auto& facts = record.surface();
    std::vector<std::uint32_t> namespaces;
    for (std::uint32_t row = 0; row < facts.defs.size(); ++row) {
        if (facts.defs.kind[row] == extract::DefKind::module) {
            namespaces.push_back(row);
        }
    }
    record.import_scopes.assign(facts.imports.size(), extract::kNone);
    for (std::uint32_t i = 0; i < facts.imports.size(); ++i) {
        const auto span = facts.imports.range[i].bytes;
        for (const auto row : namespaces) {
            const auto scope = facts.defs.range[row].bytes;
            if (scope.begin <= span.begin && span.end <= scope.end) {
                record.import_scopes[i] = row;
            }
        }
    }
}

Outcome Lookup::imported(Sid name, std::string_view text, extract::RefContext context,
                         std::uint32_t enclosing) {
    const auto rows = self_.imports_by_name.find(name);
    auto scope = extract::kNone;
    const auto in_scope = [&](std::uint32_t row) {
        return self_.import_scopes.empty() || self_.import_scopes[row] == scope;
    };
    if (!rows.empty() && !self_.import_scopes.empty()) {
        const auto& defs = self_.surface().defs;
        for (auto row = enclosing; row != extract::kNone; row = defs.parent[row]) {
            if (defs.kind[row] == extract::DefKind::module) {
                scope = row;
                if (self_.language == "php" || std::ranges::any_of(rows, in_scope)) {
                    break;
                }
                scope = extract::kNone;
            }
        }
    }
    std::vector<SymRef> members;
    bool external_static = false;
    bool named_static = false;
    const bool java_call = self_.language == "java" && context == extract::RefContext::call;
    if (std::ranges::any_of(rows, in_scope)) {
        for (const auto i : rows) {
            if (!in_scope(i)) {
                continue;
            }
            const auto& imp = self_.imports[i];
            const auto spec = self_.surface().str(self_.surface().imports.spec[i]);
            if (self_.language == "java" && spec.starts_with("static ")) {
                named_static = true;
                if (imp.external) {
                    external_static = true;
                } else {
                    const auto type = spec.substr(7, spec.rfind('.') - 7);
                    const auto matching = java_static_members(imp.targets, type, text, context);
                    members.insert(members.end(), matching.begin(), matching.end());
                }
                continue;
            }
            if (imp.external) {
                Outcome o;
                o.kind = Outcome::Kind::external;
                return o;
            }
            if (imp.declaring_only && self_.language == "csharp") {
                auto matches =
                    detail::csharp_alias_declarations(ws_, self_, i, consult(imp.original));
                std::erase_if(matches, [&](SymRef ref) {
                    return !accepts(context, rec(ref.file).surface().defs.kind[ref.def]);
                });
                if (!matches.empty()) {
                    return Outcome::of(std::move(matches), graph::Provenance::resolved);
                }
                continue;
            }
            if (imp.declaring_only) {
                const auto declared = consult(imp.original);
                std::vector<SymRef> found;
                for (const auto file : imp.targets) {
                    const auto& target = rec(file);
                    for (const auto row : target.by_name.find(declared)) {
                        ++ws_.candidates_examined;
                        if (accepts(context, target.surface().defs.kind[row]) &&
                            (!spec.starts_with("static ") || target.is_static(row)) &&
                            target.declares_import(spec, row)) {
                            found.push_back({file, row});
                        }
                    }
                }
                if (!found.empty()) {
                    return Outcome::of(std::move(found), graph::Provenance::resolved);
                }
                continue;
            }
            auto o = in_exports(imp.targets, imp.original.empty() ? text : imp.original, context);
            if (o.kind != Outcome::Kind::none) {
                return o;
            }
        }
        // Calls can pass to on-demand imports when named imports are inapplicable.
        // The extracted call facts do not prove applicability.
        if (!java_call || !named_static) {
            return static_import_outcome(std::move(members), external_static,
                                         Outcome::Kind::parked);
        }
    }
    const auto named_members = members.size();
    std::vector<FileId> wild;
    for (const auto i : self_.wildcard_imports) {
        const auto& imp = self_.imports[i];
        if ((self_.language == "java" || self_.language == "kotlin") && !imp.original.empty()) {
            const auto spec = self_.surface().str(self_.surface().imports.spec[i]);
            if (self_.language == "java" && spec.starts_with("static ")) {
                external_static = external_static || (java_call && imp.external);
                auto on_demand = java_static_members(imp.targets, imp.original, text, context);
                remove_shadowed_java_imports(std::span(members).first(named_members), on_demand);
                members.insert(members.end(), on_demand.begin(), on_demand.end());
                continue;
            }
            if (named_static) {
                continue;
            }
            const auto request = imp.original + "." + std::string(text);
            for (const auto file : imp.targets) {
                const auto& target = rec(file);
                for (const auto row : target.by_name.find(name)) {
                    ++ws_.candidates_examined;
                    const auto kind = target.surface().defs.kind[row];
                    const bool imported =
                        self_.language != "java" || accepts(extract::RefContext::type, kind);
                    if (imported && accepts(context, kind) &&
                        target.declares_import(request, row)) {
                        members.push_back({file, row});
                    }
                }
            }
        } else if (!named_static) {
            wild.insert(wild.end(), imp.targets.begin(), imp.targets.end());
        }
    }
    if (named_static || external_static) {
        const auto missing = named_static ? Outcome::Kind::parked : Outcome::Kind::none;
        return static_import_outcome(std::move(members), external_static, missing);
    }
    auto exported = in_exports(wild, text, context);
    if (members.empty() || exported.kind == Outcome::Kind::over_cap) {
        return exported;
    }
    members.insert(members.end(), exported.targets.begin(), exported.targets.end());
    return Outcome::of(std::move(members), graph::Provenance::resolved);
}

std::vector<std::string> import_stems(std::string_view spec) {
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&] {
        const auto s = paths::without_extension(cur);
        if (!s.empty() && std::ranges::find(out, s) == out.end()) {
            out.emplace_back(s);
        }
        cur.clear();
    };
    for (const char c : spec) {
        if (c == '/' || c == '.' || c == ':' || c == '{' || c == '}' || c == ',' || c == ' ' ||
            c == '\\') {
            flush();
        } else {
            cur += c;
        }
    }
    flush();
    if (out.empty()) {
        out.emplace_back(); // "." / "..": re-resolved whenever any file comes or goes
    }
    return out;
}

std::vector<std::string_view> file_stems(std::string_view path) {
    std::vector<std::string_view> out{paths::stem(path), {}};
    if (const auto dir = paths::basename(paths::dirname(path)); !dir.empty()) {
        out.push_back(dir);
    }
    return out;
}

std::string_view family(std::string_view language) noexcept {
    if (language == "typescript" || language == "tsx" || language == "javascript") {
        return "js";
    }
    if (language == "c" || language == "cpp") {
        return "c";
    }
    return language;
}

std::string zeitwerk_path(std::string_view constant) {
    std::string out;
    while (!constant.empty()) {
        const auto sep = constant.find("::");
        if (!out.empty()) {
            out += '/';
        }
        out += underscore(constant.substr(0, sep));
        constant = sep == std::string_view::npos ? std::string_view{} : constant.substr(sep + 2);
    }
    return out;
}

std::vector<FileId> zeitwerk_files(std::string_view constant, const FileSet& files) {
    const auto rel = zeitwerk_path(constant) + ".rb";
    std::vector<FileId> out;
    for (const auto id : files.by_basename(paths::basename(rel))) {
        const auto p = files.path(id);
        if (!p.ends_with(rel)) {
            continue;
        }
        const auto root = p.substr(0, p.size() - rel.size());
        // lib/ or app/<anything>/ — Rails autoloads every app/* directory.
        const bool app =
            root.starts_with("app/") && std::ranges::count(root, '/') == 2 && root.ends_with('/');
        if (root == "lib/" || app || root.empty()) {
            out.push_back(id);
        }
    }
    return out;
}

Outcome Lookup::imported_member(Sid receiver, std::string_view name, extract::RefContext context) {
    for (const auto row : self_.imports_by_name.find(receiver)) {
        const auto& imp = self_.imports[row];
        if (imp.external) {
            Outcome out;
            out.kind = Outcome::Kind::external;
            return out;
        }
        if (auto out = in_exports(imp.targets, name, context); out.found()) {
            return out;
        }
    }
    return {};
}

} // namespace ulsp::analysis::resolve
