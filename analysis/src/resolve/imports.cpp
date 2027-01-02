#include "imports.hpp"

#include "analysis/parse/language_registry.hpp"
#include "analysis/resolve/import_files.hpp"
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
#include <utility>
#include <variant>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

void add_if(const FileSet& files, std::string_view path, std::vector<FileId>& out) {
    if (const auto id = files.find(path); id && std::ranges::find(out, *id) == out.end()) {
        out.push_back(*id);
    }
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

/// The directories that `resolver` starts at, without a `/` behind them.
std::vector<std::string_view> roots_of(const plugin::ImportResolver& resolver,
                                       std::string_view importer) {
    std::vector<std::string_view> out;
    if (resolver.kind == plugin::ResolverKind::relative) {
        out.push_back(paths::dirname(importer));
        return out;
    }
    for (const std::string_view root : resolver.roots) {
        out.push_back(root.ends_with('/') ? root.substr(0, root.size() - 1) : root);
    }
    return out;
}

/// Adds the files that `rel` is below `root`; none where it climbs out of the workspace.
void add_below(const FileSet& files, const plugin::ImportResolver& resolver, std::string_view root,
               std::string_view rel, std::vector<FileId>& out) {
    const auto base = paths::join(root, rel);
    if (!base) {
        return;
    }
    if (resolver.suffixes.empty()) {
        add_if(files, *base, out);
    }
    for (const auto& suffix : resolver.suffixes) {
        add_if(files, base->ends_with(suffix) ? *base : *base + suffix, out);
    }
}

/// `out`, what `rel` is at `root` of the workspace, with what it is in a project inside that the
/// importer is a part of: `lib/till.rb` and `backend/lib/till.rb`, asked from `backend/lib/desk/`.
/// Which of them it is says who starts the program. For a file below `root` it is the one there.
void or_of_a_project(const ImportRequest& r, const FileSet& files,
                     const plugin::ImportResolver& resolver, std::string_view root,
                     std::string_view rel, ImportResolution& out) {
    if (!root.empty() && paths::within(r.importer, root)) {
        return;
    }
    const auto itself = files.find(r.importer);
    std::vector<FileId> nearer;
    for (auto dir = paths::dirname(r.importer); !dir.empty() && nearer.empty();
         dir = paths::dirname(dir)) {
        for (const auto each : roots_of(resolver, r.importer)) {
            if (const auto inside = paths::join(dir, each); nearer.empty() && inside) {
                add_below(files, resolver, *inside, rel, nearer);
                std::erase_if(nearer, [&](FileId file) {
                    return file == itself ||
                           std::ranges::find(out.targets, file) != out.targets.end();
                });
            }
        }
    }
    out.perhaps = !nearer.empty();
    out.targets.insert(out.targets.end(), nearer.begin(), nearer.end());
}

// A plugin's `imports.resolvers`, in order (docs/plugins/schema.md): the first
// root of the first resolver with an existing candidate wins, with every
// candidate that exists under it. A callback's paths are workspace-relative.
// `beside`: those of kind `relative` are asked too.
ImportResolution resolve_with_rules(const ImportRequest& r, const FileSet& files,
                                    const parse::Language& language, bool beside = true) {
    const plugin::ImportRules& rules = language.spec().imports;
    ImportResolution out;
    out.wildcard = rules.wildcard;
    for (const auto& resolver : rules.resolvers) {
        const bool relative = resolver.kind == plugin::ResolverKind::relative;
        if (relative ? !beside : r.relative) {
            continue;
        }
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
        for (const auto root : roots_of(resolver, r.importer)) {
            add_below(files, resolver, root, rel, out.targets);
            if (!out.targets.empty()) {
                if (!relative) {
                    or_of_a_project(r, files, resolver, root, rel, out);
                }
                return out;
            }
        }
    }
    out.external = true;
    return out;
}

/// Ruby's `require "till"`: of the load path, on which a gem has its `lib`, and who runs its tests
/// `test` or `spec`. A file beside the importer is none of those elsewhere, as lib/shop/json.rb is
/// not what `require "json"` in lib/shop/read.rb gives, unless whoever starts the program says so.
ImportResolution resolve_required(const ImportRequest& r, const FileSet& files,
                                  const parse::Language& language) {
    const auto own = paths::dirname(r.importer);
    const auto folder = paths::basename(own);
    if (r.relative || r.spec.starts_with('.') || own.empty() || folder == "lib" ||
        folder == "test" || folder == "spec") {
        return resolve_with_rules(r, files, language);
    }
    if (auto loaded = resolve_with_rules(r, files, language, false); !loaded.targets.empty()) {
        return loaded;
    }
    auto found = resolve_with_rules(r, files, language);
    std::erase(found.targets, files.find(r.importer));
    found.perhaps = !found.targets.empty();
    found.external = found.targets.empty();
    return found;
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
        return native([&] { return detail::resolve_python(request, files); });
    }
    if (lang == "rust") {
        return native([] { return ImportResolution{}; }); // Lookup::rust_imports, once all are read
    }
    if (lang == "go") {
        return native([&] { return detail::resolve_go(request, ws); });
    }
    if (lang == "swift") {
        return native([&] { return detail::resolve_swift(request, ws.files); });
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
    if (lang == "ruby") {
        return resolve_required(request, files, *language);
    }
    auto found = resolve_with_rules(request, files, *language);
    return lang == "scss" ? detail::or_partial(std::move(found), request, files) : found;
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
                           .relative = is_relative(facts, i),
                           .facts = &facts,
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
    const auto unseen = rules_of(ws, language).receivers.unseen_names;
    if (unseen == extract::UnseenNames::package && imp.wildcard) {
        auto owner = spec.substr(0, spec.size() - 2);
        if (owner.starts_with("static ")) {
            owner.remove_prefix(7);
        } else {
            consulted.insert(ws.strings.intern(owner));
        }
        consulted.insert(ws.strings.intern(owner.substr(owner.rfind('.') + 1)));
    }
    if (unseen == extract::UnseenNames::package && spec.starts_with("static ") && !imp.wildcard) {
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

} // namespace ulsp::analysis::resolve
