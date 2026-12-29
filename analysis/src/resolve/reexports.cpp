// What a module re-exports (`export * from`, `export { a } from`), and the
// walk through it.
#include "analysis/extract/python_names.hpp"
#include "closed_sets.hpp"
#include "imports.hpp"
#include "lookup.hpp"
#include "paths.hpp"
#include "records.hpp"
#include "shared_packages.hpp"

#include <algorithm>
#include <array>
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
    std::uint32_t below = 0; // Python: the `import *` further down, which bind a name again
    for (auto i = static_cast<std::uint32_t>(im.size()); i-- > 0;) {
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
            line += '\x1f' + std::to_string(below++);
            line += extract::runs_for_good(facts, i) ? "" : "?";
        }
    }
    return out;
}

/// Python: the names that an `import *` further down may bind again (names_under_stars), a line
/// each.
static std::vector<std::string> starred_lines(const extract::FileFacts& facts) {
    std::vector<std::string> out;
    for (const auto& [name, stars] : extract::names_under_stars(facts)) {
        out.push_back(std::string(name) + '\x1f' + std::to_string(stars));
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
    std::ranges::move(starred_lines(facts), std::back_inserter(out));
    std::ranges::move(alias_lines(facts), std::back_inserter(out));
    return out;
}

Outcome Lookup::in_exports(std::span<const FileId> files, std::string_view name,
                           RefContext context) {
    const auto sid = consult(name);
    auto usable = [&](const FileRecord& r, std::uint32_t d) {
        ++ws_.candidates_examined;
        return accepts(context, r.surface().defs.kind[d]) && !is_member(r.surface(), d) &&
               seen_bare(self_, r, d);
    };
    std::vector<SymRef> found;
    bool barrel = false;
    for (const auto f : files) {
        const auto& r = rec(f);
        if (!r.live) {
            continue;
        }
        if (!r.exported_as.find(sid).empty()) {
            barrel = true; // `export { f as run }`: no `run` of its own is meant
        } else if (const auto rows = r.exports.find(sid); !rows.empty()) {
            for (const auto d : rows) {
                if (usable(r, d)) {
                    found.push_back({f, d});
                }
            }
            barrel = barrel || (r.language == "python" && !stars_over(r, sid, name).empty());
        } else {
            barrel = barrel || r.reexports;
        }
    }
    if (!barrel) {
        auto o = Outcome::of(std::move(found), Provenance::resolved);
        ClosedSets(*this).of_module(o);
        return o;
    }
    // A barrel (`export * from`): the walk is shared by every lookup of this
    // batch; the stems of what it followed are replayed into this file's.
    auto key = std::pair{std::vector<FileId>(files.begin(), files.end()), sid};
    auto it = ws_.export_walks.find(key);
    if (it == ws_.export_walks.end()) {
        Workspace::ExportWalk walk;
        std::vector<std::pair<FileId, Sid>> visited;
        walk_exports(files, sid, name, 0, visited, walk);
        it = ws_.export_walks.emplace(std::move(key), std::move(walk)).first;
    }
    const auto& walk = it->second;
    consulted_.insert(walk.names.begin(), walk.names.end());
    for (const auto k : walk.missing) {
        follow(k);
    }
    found.clear();
    for (const auto ref : walk.defs) {
        if (usable(rec(ref.file), ref.def)) {
            found.push_back(ref);
        }
    }
    auto o = Outcome::of(std::move(found), Provenance::resolved);
    ClosedSets(*this).of_module(o);
    if (walk.guessed) {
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

void Lookup::walk_exports(std::span<const FileId> files, Sid sid, std::string_view name,
                          std::uint32_t depth, std::vector<std::pair<FileId, Sid>>& visited,
                          Workspace::ExportWalk& out) {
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
            const auto key = (std::uint64_t{f} << 32U) | i;
            auto it = ws_.reexport_targets.find(key);
            if (it == ws_.reexport_targets.end()) {
                auto res = resolve_import({.language = r.language,
                                           .importer = ws_.files.path(f),
                                           .spec = r.surface().str(im.spec[i]),
                                           .bound = r.language == "python"
                                                        ? python_members(r.surface(), i)
                                                        : std::vector<std::string_view>{}},
                                          ws_);
                it = ws_.reexport_targets.emplace(key, std::move(res.targets)).first;
            }
            if (it->second.empty()) {
                out.missing.push_back(key);
                out.outside = true;
            }
            // `export { f as run } from`: there it is `f`. `export { default as run }`: where that
            // module does not say what its default is, most likely one called `run`, unproven.
            auto there = exported_name(r, i, as);
            // A copy: the recursion may rehash the map.
            const auto targets = module_exporters(ws_.files, r.language,
                                                  r.surface().str(im.spec[i]), it->second, there);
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
                there = said ? kDefaultExport : called;
            }
            there = there.empty() ? called : there;
            const auto next = ws_.strings.intern(there);
            if (next != sid) {
                out.names.push_back(next);
            }
            walk_exports(targets, next, there, depth + 1, visited, out);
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
        const bool python = r.language == "python";
        const auto stars = stars_over(r, sid, name);
        if (const auto rows = r.exports.find(sid); !rows.empty()) {
            for (const auto d : rows) {
                out.defs.push_back({f, d});
            }
            if (!python || stars.empty()) {
                continue; // its own definition shadows anything it re-exports
            }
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
        bool open = false; // an `import *` of a library may be what gives it
        const bool before = std::exchange(out.outside, false);
        for (const auto i : stars) {
            const auto had = out.defs.size();
            out.outside = false;
            pass_on(i, name, sid);
            // One below that has the name and runs whatever else does takes it from the library's.
            const bool taken = out.defs.size() != had && extract::runs_for_good(r.surface(), i);
            open = python && (out.outside || (open && !taken));
            if (python) {
                out.missing.push_back((std::uint64_t{f} << 32U) | i); // its file may go
            }
        }
        if (python && !stars.empty()) {
            out.names.push_back(ws_.strings.intern("*")); // each of those modules may get another
        }
        out.outside = before || open;
        out.guessed = out.guessed || open;
    }
}

void reexported_names(Workspace& ws, std::string_view importer, std::string_view language,
                      const extract::FileFacts& facts, FlatSet<Sid>& out,
                      const std::vector<std::string>& but) {
    if (language == "rust") {
        out.insert(ws.strings.intern(rust_uses_of(importer)));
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
        for (const auto& line : starred_lines(facts)) {
            if (!std::ranges::binary_search(but, line)) {
                out.insert(ws.strings.intern(line.substr(0, line.find('\x1f'))));
            }
        }
        const auto lines = but.empty() ? std::vector<std::string>{} : alias_lines(facts);
        for (std::uint32_t a = 0; a < names.size(); ++a) {
            if (lines.empty() || !std::ranges::binary_search(but, lines[a])) {
                out.insert(ws.strings.intern(facts.str(names[a])));
            }
        }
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
    // `from pkg import mod`: the package's own `mod` when it has one, else the file
    // pkg/mod.py, as Python's import looks.
    std::optional<FileId> submodule;
    const auto targets = exporters(row, item, &submodule);
    if (submodule &&
        in_exports(targets, item, extract::RefContext::read).kind == Outcome::Kind::none) {
        return in_exports(std::array{*submodule}, name, context);
    }
    // `import { Repo } from './a'`: `Repo.find` is the class's, no `find` of a.ts.
    const auto type = in_exports(targets, item, extract::RefContext::type);
    // `export * as shapes from './shapes'` there: a member of that module.
    if (const auto walk = ws_.export_walks.find({targets, consult(item)});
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
