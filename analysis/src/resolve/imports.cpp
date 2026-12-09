#include "imports.hpp"

#include "analysis/parse/language_registry.hpp"
#include "engine/core/error.hpp"
#include "lookup.hpp"
#include "paths.hpp"

#include <algorithm>
#include <array>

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

ImportResolution resolve_import(const ImportRequest& request, const FileSet& files,
                                const ProjectConfig& config) {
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
        return native([&] { return detail::resolve_jvm(request, files); });
    }
    if (lang == "c" || lang == "cpp") {
        return native([&] { return detail::resolve_c(request, files, config); });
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
        if (c == '/' || c == '.' || c == ':' || c == '{' || c == '}' || c == ',' || c == ' ') {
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

std::optional<SymRef> Lookup::proven_base(std::uint32_t ref) {
    const auto& facts = self_.surface();
    const auto& refs = facts.refs;
    const auto name = facts.str(refs.name[ref]);
    const auto enclosing = refs.enclosing[ref];
    const auto qualifier = facts.str(refs.receiver[ref]);
    if (qualifier.empty()) {
        auto provenance = graph::Provenance::resolved;
        const auto base = type_named(name, enclosing, provenance);
        return provenance == graph::Provenance::resolved ? base : std::nullopt;
    }
    if (self_.language != "python") {
        return std::nullopt;
    }
    const auto receiver = consult(qualifier);
    const auto scope = enclosing == extract::kNone ? enclosing : facts.defs.parent[enclosing];
    if (local(receiver, extract::RefContext::read, scope).kind != Outcome::Kind::none ||
        self_.imports_by_name.find(receiver).size() != 1) {
        return std::nullopt;
    }
    const auto base = imported_member(receiver, name, extract::RefContext::type);
    if (!base.certain() || base.provenance != graph::Provenance::resolved) {
        return std::nullopt;
    }
    return base.targets.front();
}

} // namespace ulsp::analysis::resolve
