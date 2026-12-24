// Import resolution for the JVM (Java/Kotlin packages over source roots) and
// PHP (composer PSR-4): languages whose imports name a package or a class,
// never a file.
#include "analysis/resolve/jvm_source_roots.hpp"
#include "analysis/resolve/project_config.hpp"
#include "imports.hpp"
#include "lookup.hpp"
#include "paths.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::RefContext;

// The JVM source roots `importer` sees. In a Gradle/Maven source set
// (`<p>/src/<set>/<kotlin|java>/...`, the leftmost such run of segments): both
// language roots of its set and of `main`, since a package spans main and test
// and Kotlin and Java; nothing above `<p>`, which is another tree
// (`all` = true: every root counts). Elsewhere: the importer's ancestors,
// nearest first (`all` = false: the nearest root holding the name wins).
JvmSourceRoots jvm_source_roots(std::string_view importer) {
    for (auto at = importer.find("src/"); at != std::string_view::npos;
         at = importer.find("src/", at + 1)) {
        if (at != 0 && importer[at - 1] != '/') {
            continue;
        }
        const auto set_end = importer.find('/', at + 4);
        const auto lang_end =
            set_end == std::string_view::npos ? set_end : importer.find('/', set_end + 1);
        if (lang_end == std::string_view::npos) {
            break;
        }
        const auto lang = importer.substr(set_end + 1, lang_end - set_end - 1);
        if (lang != "kotlin" && lang != "java") {
            continue;
        }
        const std::string project(importer.substr(0, at));
        const auto set = importer.substr(at + 4, set_end - at - 4);
        JvmSourceRoots out{.dirs = {}, .all = true};
        // Kotlin Multiplatform's `jvmTest` sees `jvmMain`, `commonTest` and `commonMain`.
        const std::string target(set.substr(0, set.size() - (set.ends_with("Test") ? 4 : 0)));
        std::vector<std::string> sets{std::string(set), "main"};
        if (set.ends_with("Test")) {
            sets.insert(sets.end(), {target + "Main", "commonTest", "commonMain"});
        } else if (set.ends_with("Main")) {
            sets.emplace_back("commonMain");
        }
        for (const auto& s : sets) {
            for (const std::string_view l : {"kotlin", "java"}) {
                auto dir = project;
                dir.append("src/").append(s).append("/").append(l);
                if (std::ranges::find(out.dirs, dir) == out.dirs.end()) {
                    out.dirs.push_back(std::move(dir));
                }
            }
        }
        return out;
    }
    JvmSourceRoots out;
    for (std::string_view dir = paths::dirname(importer);; dir = paths::dirname(dir)) {
        out.dirs.emplace_back(dir);
        if (dir.empty()) {
            return out;
        }
    }
}

// `package shop` is one in src/test/kotlin/shop and src/main/java/shop, whatever the
// directories: a test names what it tests without importing it.
Outcome Lookup::jvm_package(Sid name, extract::RefContext context) {
    const auto entries = ws_.names.by_name(name);
    if (entries.size() > std::size_t{4} * kCandidateCap) {
        return {}; // global() reports it over the cap; bounded work either way
    }
    std::vector<SymRef> found;
    for (const auto& e : entries) {
        ++ws_.candidates_examined;
        const auto& there = rec(e.ref.file);
        const auto& defs = there.surface().defs;
        if (e.ref.file != file_ && there.live && there.package == self_.package &&
            e.family == self_.family && defs.parent[e.ref.def] == extract::kNone &&
            there.def_qname[e.ref.def] == name && !is_member(there.surface(), e.ref.def) &&
            accepts(context, e.kind) &&
            defs.visibility[e.ref.def] != extract::Visibility::private_) {
            found.push_back(e.ref);
        }
    }
    if (found.empty()) {
        return {}; // most names: the roots are not worth building
    }
    jvm_source_roots(ws_.files.path(file_))
        .restrict(found, [&](SymRef ref) { return ws_.files.path(ref.file); }, false);
    return Outcome::of(std::move(found), graph::Provenance::resolved);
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

bool jvm_file(const FileRecord& target) {
    return target.language == "kotlin" || target.language == "java";
}

std::string_view last_segment(std::string_view spec) {
    return spec.substr(spec.rfind('.') + 1);
}

// Lookup by declared identity first, then apply the source-root boundary.
std::vector<FileId> visible_files(const Workspace& ws, const JvmSourceRoots& roots,
                                  std::vector<FileId> candidates, bool unique_external) {
    std::ranges::sort(candidates);
    const auto duplicates = std::ranges::unique(candidates);
    candidates.erase(duplicates.begin(), duplicates.end());
    roots.restrict(candidates, [&](FileId file) { return ws.files.path(file); }, unique_external);
    return candidates;
}

std::vector<FileId> declaring_files(Workspace& ws, std::string_view spec, bool must_be_type) {
    std::vector<FileId> out;
    for (const auto& entry : ws.names.by_name(ws.strings.intern(last_segment(spec)))) {
        ws.candidates_examined.step();
        const auto& target = ws.records[entry.ref.file];
        if (entry.global && jvm_file(target) &&
            (!must_be_type || accepts(extract::RefContext::type, entry.kind)) &&
            target.declares_import(spec, entry.ref.def)) {
            out.push_back(entry.ref.file);
        }
    }
    return out;
}

} // namespace

void watch_java_bases(Workspace& ws, const FileRecord& record, const FactsSource* previous,
                      FlatSet<FileId>& dirty) {
    if (record.language != "java" || previous == nullptr) {
        return;
    }
    using Base = std::tuple<std::string_view, std::string_view, std::string_view, std::string_view>;
    const auto bases = [](const extract::FileFacts& facts) {
        std::vector<Base> out;
        const auto& r = facts.refs;
        for (std::uint32_t row = 0; row < r.size(); ++row) {
            const auto owner = r.enclosing[row];
            if (r.context[row] == extract::RefContext::inherit && owner != extract::kNone) {
                out.emplace_back(facts.str(facts.defs.name[owner]),
                                 facts.str(facts.defs.qualified_name[owner]),
                                 facts.str(r.receiver[row]), facts.str(r.name[row]));
            }
        }
        return out;
    };
    const auto& now = record.surface();
    const auto& before = previous->surface();
    const auto old_bases = bases(before);
    const auto new_bases = bases(now);
    const auto unchanged_imports = std::ranges::equal(
        before.imports.spec, now.imports.spec, {},
        [&](extract::StrRef spec) { return before.str(spec); },
        [&](extract::StrRef spec) { return now.str(spec); });
    if (old_bases == new_bases && unchanged_imports) {
        return;
    }
    for (const auto* declarations : {&old_bases, &new_bases}) {
        for (const auto& base : *declarations) {
            ws.reverse.dependents_of_name(ws.strings.intern(std::get<0>(base)), dirty);
        }
    }
}

ImportResolution resolve_jvm(const ImportRequest& r, Workspace& ws) {
    ImportResolution out;
    auto spec = r.spec;
    const bool static_import = spec.starts_with("static ");
    if (static_import) {
        spec.remove_prefix(7);
    }
    const auto roots = jvm_source_roots(r.importer);
    out.wildcard = spec.ends_with(".*");
    if (out.wildcard) {
        spec.remove_suffix(2);
        if (!static_import) {
            const auto files = ws.names.in_package(ws.strings.intern(spec));
            std::vector<FileId> jvm;
            std::ranges::copy_if(files, std::back_inserter(jvm),
                                 [&](FileId file) { return jvm_file(ws.records[file]); });
            out.targets = visible_files(ws, roots, std::move(jvm), false);
        }
        if (out.targets.empty()) {
            out.targets =
                visible_files(ws, roots, declaring_files(ws, spec, true), r.language == "java");
            // An owner wildcard resolves member names using its complete path.
            out.original = spec;
        }
    } else {
        out.original = last_segment(spec);
        out.declaring_only = !static_import;
        const auto declaration = static_import ? spec.substr(0, spec.rfind('.')) : spec;
        out.targets =
            visible_files(ws, roots, declaring_files(ws, declaration, r.language == "java"),
                          r.language == "java");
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
