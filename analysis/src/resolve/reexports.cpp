// What a module re-exports (`export * from`, `export { a } from`), and the
// walk through it.
#include "analysis/extract/block_scopes.hpp"
#include "closed_sets.hpp"
#include "imports.hpp"
#include "lookup.hpp"
#include "lua_modules.hpp"
#include "paths.hpp"
#include "python_exports.hpp"
#include "python_uses.hpp"
#include "records.hpp"
#include "shared_packages.hpp"

#include <algorithm>
#include <iterator>
#include <ranges>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::RefContext;
using graph::Provenance;

/// The imports that a file re-exports, as reexports_of() has them; empty for any other.
static std::vector<std::string> reexport_lines(const extract::FileFacts& facts) {
    const auto& im = facts.imports;
    std::vector<std::string> out(im.size());
    std::uint32_t stars = 0;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        if (!exports_import(facts, i)) {
            continue;
        }
        auto& line = out[i];
        line = facts.str(im.spec[i]);
        for (std::uint32_t k = 0; k < im.bound_count[i]; ++k) {
            line += '\x1f';
            line += facts.str(im.bound_names[im.first_bound[i] + k]);
            line += '=';
            line += facts.str(im.exported_names[im.first_bound[i] + k]);
        }
        if (facts.language == "python" && exports_all(facts, i)) {
            // The last of several that have a name gives it.
            line += '\x1f' + std::to_string(stars++);
            line += extract::bound_by_import(facts, i, im.first_bound[i]).sure ? "" : "?";
        }
    }
    return out;
}

/// What its file exports under names of its own (`export { f as run }`), a line each.
static std::vector<std::string> alias_lines(const extract::FileFacts& facts) {
    std::vector<std::string> out;
    const auto& im = facts.imports;
    const auto& aliases = *facts.namespace_aliases;
    std::vector<std::pair<std::string_view, std::uint32_t>> bound; // what it imports, by name
    for (std::uint32_t k = 0; aliases.size() != 0 && k < im.bound_names.size(); ++k) {
        if (im.exported_names[k].length != 0) {
            bound.emplace_back(facts.str(im.bound_names[k]), k);
        }
    }
    std::ranges::sort(bound);
    for (std::uint32_t a = 0; a < aliases.size(); ++a) {
        const auto target = facts.str(aliases.target[a]);
        auto line = std::string(facts.str(aliases.name[a])) + '=' + std::string(target);
        for (const auto& [_, k] : std::ranges::equal_range(
                 bound, target, {}, &std::pair<std::string_view, std::uint32_t>::first)) {
            line += '\x1f' + std::string(facts.str(im.spec[import_of(im, k)])) + '\x1f' +
                    std::string(facts.str(im.exported_names[k]));
        }
        out.push_back(std::move(line));
    }
    return out;
}

std::vector<std::string> reexports_of(StringPool& strings, const extract::FileFacts& facts) {
    std::vector<std::string> out;
    const auto& im = facts.imports;
    if (facts.language == "rust") {
        // A module inside this one sees what a private `use` shows too.
        for (const auto& use : RustUses(strings, facts).all) {
            if (use.in_block) {
                continue;
            }
            std::string line(use.reexport ? "pub" : use.restriction);
            line += use.given ? "given" : use.conditional ? "#[cfg]" : "";
            line += use.of_crate ? "extern" : "";
            for (const auto& part : use.path) {
                line += part + "::";
            }
            out.push_back(line + '\x1f' + use.bound + '\x1f' + use.space);
        }
        for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
            if ((facts.defs.modifiers[d] & extract::modifier::relocated) != 0) {
                out.push_back("path " + std::string(facts.str(facts.defs.qualified_name[d])) +
                              '\x1f' + std::string(facts.receiver_of(d)));
            }
        }
        // A macro called among the items may write any of them (RustPaths::Query::writes_items).
        for (std::size_t i = 0; i < facts.macro_blocks.size(); ++i) {
            if (const auto at = facts.macro_blocks[i]; at.empty()) {
                const auto in = extract::definition_at(facts, at.begin);
                out.push_back("items " + std::string(facts.str(facts.macro_names[i])) + '\x1f' +
                              std::string(in == extract::kNone
                                              ? std::string_view{}
                                              : facts.str(facts.defs.qualified_name[in])));
            }
        }
        // A macro is seen below it: which of the file's modules that is, and of its calls that
        // are given items.
        const auto shows = [&](std::uint32_t d) { // a macro, or those of a file
            return facts.defs.kind[d] == extract::DefKind::macro ||
                   (facts.defs.kind[d] == extract::DefKind::module &&
                    (facts.defs.modifiers[d] & extract::modifier::exported) != 0);
        };
        const auto rows = std::views::iota(0U, static_cast<std::uint32_t>(facts.defs.size()));
        if (std::ranges::any_of(rows, shows)) {
            const auto& given = *facts.given;
            std::uint32_t call = 0;
            for (const auto d : rows) {
                for (; call < given.size() &&
                       given.text[call].begin <= facts.defs.range[d].bytes.begin;
                     ++call) {
                    out.push_back("given " + std::string(facts.str(given.macro[call])));
                }
                if (shows(d) || facts.defs.kind[d] == extract::DefKind::module) {
                    // `#[macro_use]` and `#[cfg]` on it say what is in scope below.
                    namespace m = extract::modifier;
                    const auto how =
                        facts.defs.modifiers[d] & (m::exported | m::conditional | m::given);
                    out.push_back("macro " + std::to_string(how) + ' ' +
                                  std::string(facts.str(facts.defs.name[d])));
                }
            }
        }
        return out;
    }
    auto lines = reexport_lines(facts);
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        if (exports_import(facts, i)) {
            out.push_back(std::move(lines[i]));
        }
    }
    if (c_family(facts.language)) {
        return out;
    }
    std::ranges::move(bound_lines(facts), std::back_inserter(out));
    std::ranges::move(added_to(facts), std::back_inserter(out));
    std::ranges::move(alias_lines(facts), std::back_inserter(out));
    return out;
}

Outcome Lookup::in_exports(std::span<const FileId> files, std::string_view name,
                           RefContext context) {
    const auto sid = consult(name);
    Workspace::ExportWalk own;
    bool barrel = false;
    for (const auto f : files) {
        const auto& r = rec(f);
        if (!r.live) {
            continue;
        }
        if (r.language == "python" ? !PythonUses(*this).defines(f, sid)
                                   : !r.exported_as.find(sid).empty()) {
            barrel = true; // `export { f as run }`: no `run` of its own is meant
        } else if (const auto rows = r.exports.find(sid); !rows.empty() && !r.keeps(sid)) {
            for (const auto d : rows) {
                own.defs.push_back({f, d});
            }
        } else {
            barrel = barrel || r.reexports;
        }
    }
    // A barrel (`export * from`) is walked.
    return of_walk(barrel ? exported(files, sid, extract::kNone) : own, context);
}

const Workspace::ExportWalk& Lookup::exported(std::span<const FileId> of, Sid name,
                                              std::uint32_t at) {
    // Shared by every lookup of this batch; the stems of what it followed are
    // replayed into this file's.
    const WalkAsked key{.files = of, .name = name, .at = at};
    auto it = ws_.export_walks.find(key);
    if (it == ws_.export_walks.end()) {
        Workspace::ExportWalk walk;
        if (self_.language == "python") {
            walk = python_exports(ws_, of, name, at);
        } else {
            std::vector<std::pair<FileId, Sid>> visited;
            walk_exports(of, name, 0, visited, walk);
        }
        it = ws_.export_walks.emplace(WalkKey(key), std::move(walk)).first;
    }
    return asked(it->second);
}

const Workspace::ExportWalk& Lookup::asked(const Workspace::ExportWalk& walk) {
    consulted_.insert(walk.names.begin(), walk.names.end());
    for (const auto file : walk.circles) {
        const auto& all = python_circle(ws_, file); // which nobody consults but as a whole
        if (consulted_.insert(all.front()).second) {
            consulted_.insert(all.begin(), all.end());
        }
    }
    for (const auto k : walk.missing) {
        follow(k);
    }
    return walk;
}

/// `called`: a use of `context` that is no module's, though that could mean one.
Outcome Lookup::of_walk(const Workspace::ExportWalk& walk, RefContext context, bool called) {
    std::vector<SymRef> found;
    for (const auto ref : walk.defs) {
        ++ws_.candidates_examined;
        const auto& r = rec(ref.file);
        if (accepts(context, r.surface().defs.kind[ref.def]) && !is_member(r.surface(), ref.def) &&
            seen_bare(self_, r, ref.def)) {
            found.push_back(ref);
        }
    }
    const bool one = found.size() == 1;
    auto o = Outcome::of(std::move(found), Provenance::resolved);
    ClosedSets(*this).of_module(o);
    // What is called, or stands for a type, is no module.
    const bool module =
        context == RefContext::read && !called && walk.modules.size() + walk.folders != 0;
    if (walk.guessed || (one && (walk.several || (self_.language == "python" && module)))) {
        o.demote();
    }
    return o;
}

/// Each of `files` says which definition its default export is, or which one of another module.
bool Lookup::says_default(std::span<const FileId> files) {
    const auto sid = consult(kDefaultExport);
    return !files.empty() && std::ranges::all_of(files, [&](FileId file) {
        const auto& r = rec(file);
        return r.live && (!r.exported_as.find(sid).empty() ||
                          std::ranges::any_of(r.bound.find(sid), [&](std::uint32_t k) {
                              return exports_import(r.surface(), import_of(r.surface().imports, k));
                          }));
    });
}

void Lookup::follow(std::uint64_t statement) {
    if (stemmed_.insert(statement).second) {
        const auto& facts = rec(static_cast<FileId>(statement >> 32U)).surface();
        for (auto& s : import_stems(facts.str(facts.imports.spec[statement & 0xFFFFFFFFU]))) {
            stems_.push_back(std::move(s));
        }
    }
}

const std::vector<FileId>& Lookup::leads_to(FileId file, std::uint32_t import) {
    const auto key = (std::uint64_t{file} << 32U) | import;
    auto it = ws_.reexport_targets.find(key);
    if (it == ws_.reexport_targets.end()) {
        const auto& r = rec(file);
        auto res = resolve_import({.language = r.language,
                                   .importer = ws_.files.path(file),
                                   .spec = r.surface().str(r.surface().imports.spec[import]),
                                   .bound = {}},
                                  ws_);
        it = ws_.reexport_targets.emplace(key, std::move(res.targets)).first;
    }
    return it->second;
}

void Lookup::walk_exports(std::span<const FileId> files, Sid sid, std::uint32_t depth,
                          std::vector<std::pair<FileId, Sid>>& visited,
                          Workspace::ExportWalk& out) {
    const auto name = ws_.strings.str(sid);
    // A chain of barrels deeper than this is a cycle the visited set missed
    // or a pathological tree: past it the name stays unresolved, never guessed.
    constexpr std::uint32_t max_reexport_depth = 8;
    for (const auto f : files) {
        ws_.candidates_examined.step();
        if (std::ranges::find(visited, std::pair{f, sid}) != visited.end()) {
            continue;
        }
        visited.emplace_back(f, sid);
        const auto& r = rec(f);
        if (!r.live) {
            continue;
        }
        const auto& im = r.surface().imports;
        // What statement `i` brings in as `called`, in the module it names.
        const auto pass_on = [&](std::uint32_t i, std::string_view called, Sid as) {
            ws_.candidates_examined.step();
            const auto targets = leads_to(f, i); // a copy: the recursion may rehash the map
            if (targets.empty()) {
                out.missing.push_back((std::uint64_t{f} << 32U) | i);
            }
            // `export { f as run } from`: there it is `f`. `export { default as run }`: where that
            // module does not say what its default is, most likely one called `run`, unproven.
            auto there = exported_name(r, i, as);
            if (there == extract::kWholeModule) {
                std::ranges::copy_if(targets, std::back_inserter(out.modules), [&](FileId module) {
                    return std::ranges::find(out.modules, module) == out.modules.end();
                });
                return;
            }
            if (takes_default(r.surface(), i, there)) {
                const bool said = says_default(targets);
                out.guessed = out.guessed || !said;
                out.names.push_back(ws_.strings.intern(kDefaultExport));
                out.names.push_back(ws_.strings.intern(extract::kExports));
                std::ranges::copy_if(targets, std::back_inserter(out.made), [&](FileId module) {
                    return !said && rec(module).made != extract::kNone &&
                           std::ranges::find(out.made, module) == out.made.end();
                });
                there = said ? kDefaultExport : called;
            }
            there = there.empty() ? called : there;
            const auto next = ws_.strings.intern(there);
            if (next != sid) {
                out.names.push_back(next);
            }
            walk_exports(targets, next, depth + 1, visited, out);
        };
        if (const auto given = r.exported_as.find(sid); !given.empty()) {
            const auto called =
                r.surface().str(r.surface().namespace_aliases->target[given.front()]);
            const auto own = ws_.strings.intern(called);
            if (own != sid) {
                out.names.push_back(own);
            }
            const auto rows = r.exports.find(own);
            for (const auto d : rows) {
                out.defs.push_back({f, d});
            }
            if (!rows.empty() || depth == max_reexport_depth) {
                continue;
            }
            for (const auto k : r.bound.find(own)) {
                // Not a module by `require`, which has no name there.
                if (const auto i = import_of(im, k);
                    !exports_import(r.surface(), i) &&
                    (im.exported_names[k].length != 0 || takes_default(r.surface(), i, {}))) {
                    pass_on(i, called, own);
                }
            }
            continue;
        }
        if (const auto rows = r.exports.find(sid); !rows.empty() && !r.keeps(sid)) {
            for (const auto d : rows) {
                out.defs.push_back({f, d});
            }
            continue; // its own definition shadows anything it re-exports
        }
        if (depth == max_reexport_depth) {
            continue;
        }
        bool named = false;
        for (const auto k : r.bound.find(sid)) {
            if (const auto i = import_of(im, k); exports_import(r.surface(), i)) {
                pass_on(i, name, sid);
                named = true;
            }
        }
        if (named && r.unseen_names == extract::UnseenNames::es_module) {
            continue; // before any of its `export * from`, also where no file has it
        }
        for (const auto i : r.star_exports) {
            pass_on(i, name, sid);
        }
    }
}

void reexported_names(Workspace& ws, std::string_view importer, std::string_view language,
                      const extract::FileFacts& facts, FlatSet<Sid>& out,
                      const std::vector<std::string>& but) {
    if (language == "rust") {
        out.insert(ws.strings.intern(rust_uses_of(importer)));
        if (std::ranges::any_of(facts.imports.project_wide, [](auto wide) { return wide != 0; })) {
            out.insert(ws.strings.intern(rust_crates_of(importer)));
        }
        // A file a `#[path]` names, or named before, has another place in the crate: it
        // asked for what its own path says (RustPaths::Query::depend_on_place).
        for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
            if ((facts.defs.modifiers[d] & extract::modifier::relocated) != 0) {
                out.insert(ws.strings.intern(facts.str(facts.defs.name[d])));
                const auto path = facts.receiver_of(d);
                out.insert(ws.strings.intern(paths::basename(paths::without_extension(path))));
                out.insert(ws.strings.intern(paths::basename(paths::dirname(path))));
            }
        }
        return;
    }
    constexpr std::uint32_t max_reexport_depth = 8;
    if (!c_family(language)) {
        const auto& names = facts.namespace_aliases->name;
        for (const auto& line : bound_lines(facts)) {
            if (const auto name = ws.strings.find(line.substr(0, line.find('\x1f')));
                name && !std::ranges::binary_search(but, line)) {
                out.insert(*name);
            }
        }
        for (const auto& line : added_to(facts)) {
            out.insert(ws.strings.intern(line.substr(0, line.find('\x1f'))));
        }
        const auto lines = but.empty() ? std::vector<std::string>{} : alias_lines(facts);
        for (std::uint32_t a = 0; a < names.size(); ++a) {
            if (lines.empty() || !std::ranges::binary_search(but, lines[a])) {
                out.insert(ws.strings.intern(facts.str(names[a])));
            }
        }
    }
    if (language == "python") {
        return; // who asks for what an import there binds says of which module (binding_of)
    }
    const auto own = but.empty() ? std::vector<std::string>{} : reexport_lines(facts);
    std::vector<FileId> visited;
    const auto walk = [&](const auto& self, std::string_view path, std::string_view lang,
                          const extract::FileFacts& f, std::uint32_t depth) -> void {
        const auto& im = f.imports;
        for (std::uint32_t i = 0; i < im.size(); ++i) {
            if (!exports_import(f, i) ||
                (depth == 0 && !but.empty() && std::ranges::binary_search(but, own[i]))) {
                continue;
            }
            for (std::uint32_t k = 0; k < im.bound_count[i]; ++k) {
                out.insert(ws.strings.intern(f.str(im.bound_names[im.first_bound[i] + k])));
            }
            if (!exports_all(f, i) || depth == max_reexport_depth) {
                continue;
            }
            const auto res = resolve_import(
                {.language = lang, .importer = path, .spec = f.str(im.spec[i]), .bound = {}}, ws);
            for (const auto t : res.targets) {
                const auto& target = ws.records[t];
                if (!target.live || std::ranges::find(visited, t) != visited.end()) {
                    continue;
                }
                visited.push_back(t);
                target.exports.for_each_name([&](Sid name) { out.insert(name); });
                target.exported_as.for_each_name([&](Sid name) { out.insert(name); });
                self(self, ws.files.path(t), target.language, target.surface(), depth + 1);
            }
        }
    };
    walk(walk, importer, language, facts, 0);
}

Outcome Lookup::item_member(std::uint32_t row, std::string_view item, std::string_view name,
                            extract::RefContext context) {
    const auto targets = exporters(row);
    // `import { Repo } from './a'`: `Repo.find` is the class's, no `find` of a.ts.
    const auto type = in_exports(targets, item, extract::RefContext::type);
    const WalkAsked key{.files = targets, .name = consult(item), .at = extract::kNone};
    // `export { default as api } from './api'` of what that one makes.
    if (const auto walk = ws_.export_walks.find(key);
        walk != ws_.export_walks.end() && !walk->second.made.empty()) {
        const auto made = walk->second.made; // a copy: the next lookup may add a walk
        if (auto o = of_made(made, true, name, context); o.found()) {
            return o;
        }
    }
    // `export * as shapes from './shapes'` there: a member of that module.
    if (const auto walk = ws_.export_walks.find(key);
        walk != ws_.export_walks.end() && !walk->second.modules.empty()) {
        const auto modules = walk->second.modules; // a copy: the next lookup may add a walk
        const bool one = walk->second.one_module();
        auto o = in_exports(modules, name, context);
        if (o.kind == Outcome::Kind::none && context == extract::RefContext::call) {
            o = in_exports(modules, name, extract::RefContext::read);
        }
        if (!one) {
            o.demote();
        }
        return o;
    }
    if (!type.found()) {
        // `export const shared = new Store()`: where it is written says what it holds. Else a
        // value, or a module's re-export: what the name alone says.
        return held_member(in_exports(targets, item, extract::RefContext::read), name, context);
    }
    std::vector<SymRef> members;
    for (const auto owner : type.targets) {
        const auto found = called_on(owner, name, context);
        members.insert(members.end(), found.begin(), found.end());
    }
    auto o = Outcome::of(std::move(members), graph::Provenance::resolved);
    if (!type.certain()) {
        o.demote();
    }
    if (o.kind == Outcome::Kind::none) {
        o.kind = Outcome::Kind::parked; // another class called that may have it
    }
    return o;
}

} // namespace ulsp::analysis::resolve
