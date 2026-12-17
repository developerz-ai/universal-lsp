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
        for (const std::string_view s : {set, std::string_view{"main"}}) {
            for (const std::string_view l : {"kotlin", "java"}) {
                auto dir = project + "src/" + std::string(s) + "/" + std::string(l);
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

ImportResolution resolve_php_function(const ImportRequest& r, const Workspace& ws) {
    auto spec = r.spec.substr(kPhpFunction.size());
    spec.remove_prefix(spec.starts_with('\\') ? 1 : 0);
    const auto cut = spec.rfind('\\');
    ImportResolution out;
    out.original = std::string(spec.substr(cut == std::string_view::npos ? 0 : cut + 1));
    out.declaring_only = true;
    const auto name = cut == std::string_view::npos
                          ? out.original
                          : std::string(spec.substr(0, cut)) + "::" + out.original;
    if (const auto sid = ws.strings.find(name)) {
        for (const auto& e : ws.names.by_qname(*sid)) {
            if (e.kind == extract::DefKind::function &&
                ws.records[e.ref.file].language == r.language &&
                std::ranges::find(out.targets, e.ref.file) == out.targets.end()) {
                out.targets.push_back(e.ref.file);
            }
        }
    }
    out.external = out.targets.empty();
    return out;
}

ImportResolution resolve_psr4(const ImportRequest& r, const FileSet& files,
                              const ProjectConfig& config) {
    ImportResolution out;
    std::string_view spec = r.spec;
    if (spec.starts_with('\\')) {
        spec.remove_prefix(1);
    }
    // `use App\B as Bee`: the target declares B, whatever the import binds.
    out.original = std::string(spec.substr(spec.rfind('\\') + 1));
    out.declaring_only = true;
    // The longest matching prefix decides; an empty prefix is the fallback
    // namespace, as composer has it.
    for (const auto& rule : config.psr4_for(r.importer)) {
        if (!spec.starts_with(rule.prefix)) {
            continue;
        }
        std::string rel(spec.substr(rule.prefix.size()));
        std::ranges::replace(rel, '\\', '/');
        if (const auto p = paths::join(rule.dir, rel + ".php")) {
            add_if(files, *p, out.targets);
        }
        if (!out.targets.empty()) {
            break;
        }
    }
    out.external = out.targets.empty();
    return out;
}

} // namespace ulsp::analysis::resolve::detail
