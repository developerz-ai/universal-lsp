// Import resolution for the JVM (Java/Kotlin packages over source roots) and
// PHP (composer PSR-4): languages whose imports name a package or a class,
// never a file.
#include "analysis/resolve/jvm_source_roots.hpp"
#include "analysis/resolve/project_config.hpp"
#include "closed_sets.hpp"
#include "imports.hpp"
#include "kotlin_lookup.hpp"
#include "lookup.hpp"
#include "paths.hpp"
#include "shared_packages.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::RefContext;

// `package shop` is one in src/test/kotlin/shop and src/main/java/shop, whatever the
// directories: a test names what it tests without importing it.
Outcome Lookup::jvm_package(Sid name, extract::RefContext context, std::span<const Sid> packages,
                            bool imported) {
    const auto entries = ws_.names.by_name(name);
    if (entries.size() > std::size_t{4} * kCandidateCap) {
        return {}; // global() reports it over the cap; bounded work either way
    }
    std::vector<SymRef> found;
    for (const auto& e : entries) {
        ++ws_.candidates_examined;
        const auto& there = rec(e.ref.file);
        const auto& defs = there.surface().defs;
        if (e.ref.file != file_ && there.live &&
            std::ranges::find(packages, there.package) != packages.end() &&
            e.family == self_.family && defs.parent[e.ref.def] == extract::kNone &&
            there.def_qname[e.ref.def] == name && !is_member(there.surface(), e.ref.def) &&
            accepts(context, e.kind) && seen_bare(self_, there, e.ref.def) &&
            defs.visibility[e.ref.def] != extract::Visibility::private_ &&
            // Java's own word for "in this package alone" is none.
            !(imported && there.language == "java" &&
              defs.visibility[e.ref.def] == extract::Visibility::unspecified) &&
            !(imported && kept_in_module(ws_, file_, e.ref))) {
            found.push_back(e.ref);
        }
    }
    if (found.empty()) {
        return {};
    }
    ws_.jvm_roots(ws_.files.path(file_), self_.language)
        ->restrict(found, [&](SymRef ref) { return ws_.files.path(ref.file); }, imported);
    auto o = Outcome::of(std::move(found), graph::Provenance::resolved);
    ClosedSets(*this).of_places(o); // Kotlin's `expect` and `actual`
    return o;
}

std::string Lookup::php_whole(std::string_view text, std::uint32_t enclosing) {
    if (text.starts_with('\\')) {
        return std::string(text.substr(1));
    }
    auto space = enclosing;
    while (space != extract::kNone && facts_.defs.kind[space] != extract::DefKind::module) {
        space = facts_.defs.parent[space];
    }
    const auto first = text.substr(0, text.find('\\'));
    const auto rest = text.substr(first.size());
    std::vector<std::uint32_t> held;
    for (const auto row : imports_in_view(consult(first), enclosing, held)) {
        const auto spec = facts_.str(facts_.imports.spec[row]);
        if (detail::php_use_kind(spec) == detail::php_use_kind(RefContext::type) &&
            (self_.import_scopes.empty() || self_.import_scopes[row] == space)) {
            return std::string(spec.substr(spec.starts_with('\\') ? 1 : 0)) + std::string(rest);
        }
    }
    std::string whole(space == extract::kNone ? std::string_view{}
                                              : facts_.str(facts_.defs.qualified_name[space]));
    const auto relative = first == "namespace" ? rest.substr(rest.empty() ? 0 : 1) : text;
    return whole + (whole.empty() ? "" : "\\") + std::string(relative);
}

Outcome Lookup::php_named(std::string_view text, RefContext context, std::uint32_t enclosing) {
    const auto whole = php_whole(text, enclosing);
    const auto cut = whole.rfind('\\');
    const auto name = std::string_view(whole).substr(cut + 1); // npos + 1 is 0
    consult(name);
    auto o = qualified(cut == std::string::npos ? std::string_view{}
                                                : std::string_view(whole).substr(0, cut),
                       name, context, extract::kNone);
    ClosedSets(*this).of_places(o);
    if (o.kind == Outcome::Kind::none) {
        o.kind = Outcome::Kind::parked; // that class or none, whatever is called so elsewhere
    }
    return o;
}

/// What `name` is after a receiver that has a namespace in it; nothing: no such receiver.
std::optional<Outcome> Lookup::php_member(std::string_view receiver, bool path,
                                          std::string_view name, RefContext context,
                                          std::uint32_t enclosing) {
    const auto in_space = [&] { // `new Curl\Util()`, `Curl\all()`: `Curl` is a namespace
        const auto space = receiver == "\\" ? std::string{} : std::string(receiver);
        return php_named(space + "\\" + std::string(name), context, enclosing);
    };
    if (context == RefContext::instantiate && path) {
        return in_space();
    }
    const auto is_class = [&] { // the one class it names, and no namespace
        auto type = receiver == "\\" ? Outcome{} : php_named(receiver, RefContext::type, enclosing);
        const auto names = [&](SymRef to) {
            return extract::names_type(rec(to.file).surface().defs.kind[to.def]);
        };
        return type.certain() && names(type.targets.front()) ? std::move(type) : Outcome{};
    };
    if (receiver.find('\\') != std::string_view::npos) {
        const auto type = is_class(); // `Curl\Util::run()`, a class's
        if (!type.certain()) {
            return in_space();
        }
        auto o = Outcome::of(member_of(type.targets.front(), name, context, 0), type.provenance);
        if (o.kind == Outcome::Kind::none) {
            o.kind = Outcome::Kind::parked; // what a base that is not here may have
        }
        return o;
    }
    if (path && context == RefContext::call) { // `Curl::all()` is spelled as `Curl\all()` here
        if (auto o = in_space(); o.certain() && !is_class().certain()) {
            return o;
        }
    }
    return std::nullopt;
}

} // namespace ulsp::analysis::resolve

namespace ulsp::analysis::resolve::detail {

namespace {

std::string_view last_segment(std::string_view spec) {
    return spec.substr(spec.rfind('.') + 1);
}

// Lookup by declared identity first, then apply the source-root boundary.
std::vector<FileId> visible_files(Workspace& ws, const JvmSourceRoots& roots,
                                  std::vector<FileId> candidates, bool external) {
    std::ranges::sort(candidates);
    const auto duplicates = std::ranges::unique(candidates);
    candidates.erase(duplicates.begin(), duplicates.end());
    roots.restrict(candidates, [&](FileId file) { return ws.files.path(file); }, external);
    return candidates;
}

/// `family`: of the languages that share packages with the importer's, `language`.
std::vector<FileId> declaring_files(Workspace& ws, std::string_view spec, Sid family,
                                    std::string_view language, bool must_be_type) {
    std::vector<FileId> out;
    const auto name = ws.strings.intern(last_segment(spec));
    for (const auto& entry : ws.names.by_name(name)) {
        ws.candidates_examined.step();
        if (entry.global && entry.family == family &&
            (!must_be_type || accepts(extract::RefContext::type, entry.kind)) &&
            ws.records[entry.ref.file].declares_import(spec, entry.ref.def)) {
            out.push_back(entry.ref.file);
        }
    }
    for (const auto file : ws.names.file_class(name)) { // `import shop.UtilKt;`
        ws.candidates_examined.step();
        const auto& target = ws.records[file];
        if (target.family == family && target.language != language &&
            names_file_class(ws, target, spec)) {
            out.push_back(file);
        }
    }
    return out;
}

} // namespace

ImportResolution resolve_jvm(const ImportRequest& r, Workspace& ws) {
    ImportResolution out;
    auto spec = r.spec;
    const bool static_import = spec.starts_with("static ");
    if (static_import) {
        spec.remove_prefix(7);
    }
    const auto roots = ws.jvm_roots(r.importer, r.language);
    const auto family = ws.strings.intern(ws.languages.family(r.language));
    out.wildcard = spec.ends_with(".*");
    if (out.wildcard) {
        spec.remove_suffix(2);
        std::vector<FileId> jvm;
        if (!static_import) {
            const auto files = ws.names.in_package(ws.strings.intern(spec));
            std::ranges::copy_if(files, std::back_inserter(jvm),
                                 [&](FileId file) { return ws.records[file].family == family; });
            out.targets = visible_files(ws, *roots, jvm, false);
        }
        if (out.targets.empty()) {
            out.targets = visible_files(ws, *roots,
                                        declaring_files(ws, spec, family, r.language, true), true);
            // An owner wildcard resolves member names using its complete path.
            out.original = spec;
        }
        if (out.targets.empty() && !jvm.empty()) { // a package of another module alone
            out.targets = visible_files(ws, *roots, std::move(jvm), true);
            out.original = {};
        }
    } else {
        out.original = last_segment(spec);
        out.declaring_only = !static_import;
        const auto declaration = static_import ? spec.substr(0, spec.rfind('.')) : spec;
        out.targets = visible_files(
            ws, *roots, declaring_files(ws, declaration, family, r.language, r.language == "java"),
            true);
    }
    out.external = out.targets.empty();
    return out;
}

/// The files that declare `name`, qualified and in the workspace's spelling, as a `use` of
/// `context` means it.
void php_declaring(const ImportRequest& r, Workspace& ws, std::string_view name,
                   extract::RefContext context, std::vector<FileId>& out) {
    const auto sid = ws.strings.find(name);
    if (!sid) {
        return;
    }
    for (const auto& e : ws.names.by_qname(*sid)) {
        ws.candidates_examined.step();
        if (accepts(context, e.kind) && ws.records[e.ref.file].language == r.language &&
            std::ranges::find(out, e.ref.file) == out.end()) {
            out.push_back(e.ref.file);
        }
    }
}

ImportResolution resolve_php_use(const ImportRequest& r, Workspace& ws) {
    ImportResolution out;
    out.declaring_only = true;
    const auto kind = php_use_kind(r.spec);
    auto spec = r.spec.substr(kind.size());
    spec.remove_prefix(spec.starts_with('\\') ? 1 : 0);
    // `use App\B as Bee`: the target declares B, whatever the import binds.
    out.original = std::string(spec.substr(spec.rfind('\\') + 1));
    if (kind == kPhpFunction) {
        // A function's name is one in any case, its namespace's too: found by the folded
        // name, which a declaration with capitals is indexed under as well.
        out.original = php_folded(out.original);
        php_declaring(r, ws, php_folded(php_qualified(spec)), extract::RefContext::call,
                      out.targets);
        out.external = out.targets.empty();
        return out;
    }
    if (kind == kPhpConst) {
        php_declaring(r, ws, php_qualified(spec), extract::RefContext::read, out.targets);
        out.external = out.targets.empty();
        return out;
    }
    // The longest matching prefix decides; an empty prefix is the fallback
    // namespace, as composer has it.
    for (const auto& rule : ws.config.psr4_for(r.importer)) {
        if (!spec.starts_with(rule.prefix)) {
            continue;
        }
        std::string rel(spec.substr(rule.prefix.size()));
        std::ranges::replace(rel, '\\', '/');
        if (const auto p = paths::join(rule.dir, rel + ".php")) {
            add_if(ws.files, *p, out.targets);
        }
        if (!out.targets.empty()) {
            break;
        }
    }
    if (out.targets.empty()) {
        php_declaring(r, ws, php_qualified(spec), extract::RefContext::type, out.targets);
    }
    out.external = out.targets.empty();
    return out;
}

} // namespace ulsp::analysis::resolve::detail
