#include "imports.hpp"

#include "analysis/parse/language_registry.hpp"
#include "engine/core/error.hpp"
#include "lookup.hpp"
#include "paths.hpp"
#include "records.hpp"
#include "shared_packages.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <string>
#include <variant>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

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
            const auto module = (base.empty() ? "" : base + "/") + std::string(name);
            add_if(files, module + ".py", out.targets);
            add_if(files, module + "/__init__.py", out.targets);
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

/// What a `callback` resolver's `fn(spec, importing_file)` names: a
/// workspace-relative path, a list of them, or nothing (nil).
struct Named {
    std::vector<std::string> paths;
    /// The call failed (a Lua error, an overrun budget): the import is unknown.
    bool failed = false;
};

Named call_resolver(const ImportRequest& r, const parse::Language& language,
                    const plugin::ImportResolver& resolver) {
    if (!resolver.callback) {
        throw core::InvariantError("resolve::resolve_import",
                                   "a callback resolver of '" + std::string(language.id()) +
                                       "' without its function",
                                   "plugin::compile_rules sets ImportResolver::callback for one");
    }
    const std::array<plugin::Value, 2> args{std::string(r.spec), std::string(r.importer)};
    const auto result = language.callbacks().call(*resolver.callback, args);
    if (!result) {
        return {.paths = {}, .failed = true}; // counted against the plugin by the registry
    }
    const plugin::Value& value = result.value();
    Named out;
    if (const auto* one = std::get_if<std::string>(&value)) {
        out.paths.push_back(*one);
    } else if (const auto* many = std::get_if<std::vector<std::string>>(&value)) {
        out.paths = *many;
    } else if (!std::holds_alternative<std::monostate>(value)) {
        out.failed = true; // a number or a boolean names no file
    }
    return out;
}

// A plugin's `imports.resolvers`, in order (docs/plugins/schema.md): the first
// root of the first resolver with an existing candidate wins, with every
// candidate that exists under it. A callback's paths are workspace-relative.
ImportResolution resolve_with_rules(const ImportRequest& r, const FileSet& files,
                                    const parse::Language& language) {
    const plugin::ImportRules& rules = language.spec().imports;
    ImportResolution out;
    out.wildcard = rules.wildcard;
    for (const auto& resolver : rules.resolvers) {
        if (resolver.kind == plugin::ResolverKind::callback) {
            const Named named = call_resolver(r, language, resolver);
            if (named.failed) {
                return out; // unknown: neither a target nor external
            }
            for (const std::string& path : named.paths) {
                if (r.named_stems != nullptr) {
                    r.named_stems->emplace_back(paths::stem(path));
                }
                if (const auto inside = paths::join({}, path)) {
                    add_if(files, *inside, out.targets);
                }
            }
            if (!out.targets.empty()) {
                return out;
            }
            continue;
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
    const auto* language = ws.languages.find(lang);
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
        return native([] { return ImportResolution{}; }); // Lookup::rust_imports, once all are read
    }
    if (lang == "go") {
        return native([&] { return detail::resolve_go(request, ws); });
    }
    if (lang == "swift") {
        return native([&] { return detail::resolve_swift(request, files); });
    }
    if (rules_of(ws, lang).receivers.unseen_names == extract::UnseenNames::package &&
        language->spec().imports.resolvers.empty()) {
        return detail::resolve_jvm(request, ws);
    }
    if (lang == "elixir") {
        return detail::resolve_elixir(request, ws);
    }
    if (lang == "c" || lang == "cpp") {
        return native([&] { return detail::resolve_c(request, files, config); });
    }
    constexpr std::string_view here = "__DIR__";
    const bool from_here = std::ranges::find(request.bound, here) != request.bound.end();
    if (lang == "php" && !request.bound.empty() && !from_here) {
        // `use A\B\C`, `use function A\f` and `use Foo` bind a name. A require binds none:
        // a path, the plugin's resolvers only.
        return detail::resolve_php_use(request, ws);
    }
    if (lang == "php" && from_here) {
        // `require __DIR__ . '/Repo.php'`, from the requiring file's directory.
        ImportResolution out;
        auto rest = request.spec.substr(here.size());
        rest.remove_prefix(std::min(rest.find_first_not_of('/'), rest.size()));
        if (const auto path = paths::join(paths::dirname(request.importer), rest)) {
            add_if(files, *path, out.targets);
        }
        out.external = out.targets.empty();
        return out;
    }
    if (language == nullptr) {
        return {.targets = {},
                .external = true,
                .wildcard = false,
                .original = {},
                .implicit_binding = {}};
    }
    return resolve_with_rules(request, files, *language);
}

ImportResolution resolve_statement(Workspace& ws, const FileRecord& record, std::string_view path,
                                   std::uint32_t i, std::vector<std::string>* named_stems) {
    const auto& facts = record.surface();
    const auto bound =
        record.language == "python" ? python_members(facts, i) : bound_names(facts, i);
    if (record.language == "csharp") {
        return bound.empty() ? detail::resolve_csharp_namespace(ws, record, i)
                             : detail::resolve_csharp_alias(ws, record, i);
    }
    return resolve_import({.language = record.language,
                           .importer = path,
                           .spec = facts.str(facts.imports.spec[i]),
                           .bound = bound,
                           .angled = std::ranges::binary_search(facts.cpp->angled, i),
                           .named_stems = named_stems},
                          ws);
}

void detail::watch_import(Workspace& ws, std::string_view language, std::string_view spec,
                          ImportResolution& imp, FlatSet<Sid>& consulted) {
    if (language == "csharp" && imp.wildcard) {
        // A namespace's own name, and its last part: what a file gaining
        // or losing it is indexed by.
        consulted.insert(ws.strings.intern(imp.original));
        consulted.insert(ws.strings.intern(spec.substr(spec.rfind('.') + 1)));
    }
    if (language == "go") { // a package renamed is bound under another name
        consulted.insert(ws.strings.intern(imp.implicit_binding));
    }
    if (language == "elixir") { // `defmodule A.B` is named whole, `B` nested in A is not
        consulted.insert(ws.strings.intern(spec));
        consulted.insert(ws.strings.intern(spec.substr(spec.rfind('.') + 1)));
    }
    if (rules_of(ws, language).receivers.unseen_names == extract::UnseenNames::package &&
        imp.wildcard) {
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
            return !names_file_class(ws, target, spec) &&
                   std::ranges::none_of(target.by_name.find(declared), [&](std::uint32_t row) {
                       ws.candidates_examined.step();
                       return (!spec.starts_with("static ") || target.is_static(row)) &&
                              (language != "php" || accepts(php_use_kind(spec) == kPhpFunction
                                                                ? extract::RefContext::call
                                                            : php_use_kind(spec) == kPhpConst
                                                                ? extract::RefContext::read
                                                                : extract::RefContext::type,
                                                            target.surface().defs.kind[row])) &&
                              target.declares_import(spec, row);
                   });
        });
    }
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
    std::ranges::copy(swift_target_names(path), std::back_inserter(out));
    return out;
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

} // namespace ulsp::analysis::resolve
