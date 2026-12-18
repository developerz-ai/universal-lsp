// What a module re-exports (`export * from`, `export { a } from`), and the
// walk through it.
#include "imports.hpp"
#include "lookup.hpp"
#include "records.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::RefContext;
using graph::Provenance;

std::vector<std::string> reexports_of(StringPool& strings, const extract::FileFacts& facts) {
    std::vector<std::string> out;
    const auto& im = facts.imports;
    if (facts.language == "rust") {
        // A module inside this one sees what a private `use` shows too.
        for (const auto& use : RustUses(strings, facts).all) {
            if (use.in_block) {
                continue;
            }
            std::string line(use.reexport ? "pub" : "");
            line += use.conditional ? "#[cfg]" : "";
            for (const auto& part : use.path) {
                line += part + "::";
            }
            out.push_back(line + '\x1f' + use.bound + '\x1f' + use.space);
        }
        return out;
    }
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        if (im.reexport[i] == 0) {
            continue;
        }
        std::string line(facts.str(im.spec[i]));
        for (std::uint32_t k = 0; k < im.bound_count[i]; ++k) {
            line += '\x1f';
            line += facts.str(im.bound_names[im.first_bound[i] + k]);
            line += '=';
            line += facts.str(im.exported_names[im.first_bound[i] + k]);
        }
        out.push_back(std::move(line));
    }
    return out;
}

Outcome Lookup::in_exports(std::span<const FileId> files, std::string_view name,
                           RefContext context) {
    const auto sid = consult(name);
    auto usable = [&](const FileRecord& r, std::uint32_t d) {
        ++ws_.candidates_examined;
        return accepts(context, r.surface().defs.kind[d]) && !member_kind(r.surface().defs.kind[d]);
    };
    std::vector<SymRef> found;
    bool barrel = false;
    for (const auto f : files) {
        const auto& r = rec(f);
        if (!r.live) {
            continue;
        }
        if (const auto rows = r.exports.find(sid); !rows.empty()) {
            for (const auto d : rows) {
                if (usable(r, d)) {
                    found.push_back({f, d});
                }
            }
        } else {
            barrel = barrel || r.reexports;
        }
    }
    if (!barrel) {
        return Outcome::of(std::move(found), Provenance::resolved);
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
    if (walk.guessed) {
        o.demote();
    }
    return o;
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
        if (std::ranges::find(visited, std::pair{f, sid}) != visited.end()) {
            continue;
        }
        visited.emplace_back(f, sid);
        const auto& r = rec(f);
        if (!r.live) {
            continue;
        }
        if (const auto rows = r.exports.find(sid); !rows.empty()) {
            for (const auto d : rows) {
                out.defs.push_back({f, d});
            }
            continue; // its own definition shadows anything it re-exports
        }
        const auto& im = r.surface().imports;
        for (std::uint32_t i = 0; i < im.size() && depth < max_reexport_depth; ++i) {
            if (im.reexport[i] == 0) {
                continue;
            }
            bool named = im.bound_count[i] == 0; // `export * from`: every name
            for (std::uint32_t k = 0; k < im.bound_count[i] && !named; ++k) {
                named = r.surface().str(im.bound_names[im.first_bound[i] + k]) == name;
            }
            if (!named) {
                continue;
            }
            const auto key = (std::uint64_t{f} << 32U) | i;
            auto it = ws_.reexport_targets.find(key);
            if (it == ws_.reexport_targets.end()) {
                auto res = resolve_import({.language = r.language,
                                           .importer = ws_.files.path(f),
                                           .spec = r.surface().str(im.spec[i]),
                                           .bound = {}},
                                          ws_);
                it = ws_.reexport_targets.emplace(key, std::move(res.targets)).first;
            }
            if (it->second.empty()) {
                out.missing.push_back(key);
            }
            const std::vector<FileId> targets = it->second; // the recursion may rehash the map
            // `export { f as run } from`: there it is `f`. `export { default as run }`:
            // the default is most likely called `run` there too, unproven.
            auto there = exported_name(r.surface(), i, name);
            if (there == kDefaultExport) {
                out.guessed = true;
                there = name;
            }
            const auto next = there.empty() || there == name ? sid : ws_.strings.intern(there);
            if (next != sid) {
                out.names.push_back(next);
            }
            walk_exports(targets, next, next == sid ? name : there, depth + 1, visited, out);
        }
    }
}

void reexported_names(Workspace& ws, std::string_view importer, std::string_view language,
                      const extract::FileFacts& facts, FlatSet<Sid>& out) {
    if (language == "rust") {
        out.insert(ws.strings.intern(rust_uses_of(importer)));
        return;
    }
    constexpr std::uint32_t max_reexport_depth = 8;
    std::vector<FileId> visited;
    const auto walk = [&](const auto& self, std::string_view path, std::string_view lang,
                          const extract::FileFacts& f, std::uint32_t depth) -> void {
        const auto& im = f.imports;
        for (std::uint32_t i = 0; i < im.size(); ++i) {
            if (im.reexport[i] == 0) {
                continue;
            }
            for (std::uint32_t k = 0; k < im.bound_count[i]; ++k) {
                out.insert(ws.strings.intern(f.str(im.bound_names[im.first_bound[i] + k])));
            }
            if (im.bound_count[i] != 0 || depth == max_reexport_depth) {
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
                self(self, ws.files.path(t), target.language, target.surface(), depth + 1);
            }
        }
    };
    walk(walk, importer, language, facts, 0);
}

} // namespace ulsp::analysis::resolve
