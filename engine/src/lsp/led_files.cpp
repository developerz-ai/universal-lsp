#include "lsp/led_files.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "index/name_subject.hpp"
#include "lsp/imported.hpp"
#include "lsp/renamed_defs.hpp"
#include "lsp/type_imports.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::DefKind;
using analysis::graph::EdgeKind;

using Names = std::set<std::string, std::less<>>;

/// What `symbol` is called, and the type that it is a member of.
Names names_of(const Symbol& symbol) {
    Names out{symbol.name};
    const auto qualified =
        symbol.row != kNoRow ? symbol.snap->symbols().qualified_name(symbol.row)
        : symbol.view && symbol.def != kNone
            ? symbol.view->facts({}).str(symbol.view->facts({}).defs.qualified_name[symbol.def])
            : std::string_view{};
    out.emplace(indexer::owner_part(qualified));
    out.erase("");
    return out;
}

/// What name `at` of the imports of `facts` is called where it is taken from; "" where the
/// statement says no other.
std::string_view exported(const FileFacts& facts, std::uint32_t at) {
    const auto& names = facts.imports.exported_names;
    return at < names.size() ? facts.str(names[at]) : std::string_view{};
}

/// Adds to `names` what the imports of `facts` call one of them: who imports it from there knows it
/// by that alone. Whether there was such a one.
bool add_other_names(const FileFacts& facts, Names& names) {
    bool added = false;
    const auto& bound = facts.imports.bound_names;
    for (std::uint32_t at = 0; at < bound.size(); ++at) {
        const auto called = facts.str(bound[at]);
        added = (names.contains(exported(facts, at)) && called != "*" && called != "." &&
                 names.emplace(called).second) ||
                added;
    }
    return added;
}

/// Python's module has what it imports as its own, and a script's says it in a list apart.
bool hands_on_imports(const DocView& view, std::string_view language) {
    const std::string_view text = view.text();
    const auto has = [&](std::string_view word) {
        return text.find(word) != std::string_view::npos;
    };
    return language == "python" ||
           (script(language) && (has("export {") || has("export{") || has("exports")));
}

/// Whether `view`, a document of its file, has the definition of `row` no more, by whatever name.
bool gone(const DocView& view, const indexer::IndexSnapshot& snap, Row row,
          const std::stop_token& stop) {
    if (live_def(snap, row, view, stop) != kNone) {
        return false;
    }
    const auto renamed = view.renamed(snap.files()[snap.row_file(row)], stop);
    return std::ranges::none_of(renamed->called_before,
                                [&](const auto& each) { return each.second == snap.row_def(row); });
}

/// Adds the files that import one of `files`, and those that import them.
void add_importers(const indexer::IndexSnapshot& snap, std::set<std::uint32_t>& files) {
    const auto& g = snap.graph();
    std::vector<std::uint32_t> open(files.begin(), files.end());
    while (!open.empty()) {
        const auto file = open.back();
        open.pop_back();
        const auto node = snap.file_node(file);
        if (node == indexer::kNoIndex) {
            continue;
        }
        for (const auto& e : g.in(node)) {
            const auto& importer = g.ref(e.node);
            if (analysis::graph::certain_of(e.kind) == EdgeKind::imports &&
                importer.row == kNoRow && files.insert(importer.file).second) {
                open.push_back(importer.file);
            }
        }
    }
}

std::optional<std::uint32_t> file_of(Service& service, const Symbol& symbol,
                                     const indexer::IndexSnapshot& snap) {
    if (symbol.row != kNoRow) {
        return snap.row_file(symbol.row);
    }
    const auto& path = symbol.view ? symbol.view->path() : std::nullopt;
    const auto hit = path ? service.folders().locate(*path) : std::nullopt;
    return hit ? snap.file_index(hit->relative) : std::nullopt;
}

/// The parts of handed_on(), each with where it stands in the file.
std::vector<std::pair<std::uint32_t, Handed>> handed_at(const FileFacts& facts,
                                                        std::string_view name, bool all) {
    std::vector<std::pair<std::uint32_t, Handed>> out;
    const auto& imports = facts.imports;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        if (!all && imports.reexport[i] == 0) {
            continue;
        }
        const auto spec = facts.str(imports.spec[i]);
        const auto place = imports.range[i].bytes.begin;
        if (spec.ends_with('*') || (imports.bound_count[i] == 0 && imports.reexport[i] != 0)) {
            out.emplace_back(place, Handed{spec, "*", "*"});
        }
        for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
            const auto at = imports.first_bound[i] + k;
            const auto bound = facts.str(imports.bound_names[at]);
            const auto its = exported(facts, at);
            if (bound == name || its == name || bound == "*" || bound == ".") {
                out.emplace_back(place, Handed{spec, its, bound});
            }
        }
    }
    const auto& defs = facts.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        const auto parent = defs.parent[d];
        if (facts.str(defs.name[d]) == name &&
            (parent == kNone || defs.kind[parent] == DefKind::module)) {
            out.emplace_back(defs.range[d].bytes.begin, kItself);
        }
    }
    return out;
}

/// Whether what `was` and `now` say of `name`, the same of both, is in another order: in a module
/// of Python the last one counts, `from a import run` above `from b import run`.
bool says_it_in_another_order(const FileFacts& was, const FileFacts& now, std::string_view name) {
    const auto in_order = [&](const FileFacts& facts) {
        auto parts = handed_at(facts, name, true);
        std::ranges::stable_sort(parts, {}, &std::pair<std::uint32_t, Handed>::first);
        std::vector<Handed> out;
        out.reserve(parts.size());
        for (const auto& [place, part] : parts) {
            out.push_back(part);
        }
        return out;
    };
    const auto before = in_order(was);
    const auto since = in_order(now);
    // Neither says anything by a name that was given by hand: `def load` is `def read` by now.
    return before != since && !before.empty() && !since.empty() &&
           (before.back() != since.back() || std::ranges::is_permutation(before, since));
}

} // namespace

From handed_on(const FileFacts& facts, std::string_view name, bool all) {
    From out;
    for (const auto& [place, part] : handed_at(facts, name, all)) {
        out.insert(part);
    }
    return out;
}

std::set<std::uint32_t> led_files(Service& service, const Symbol& symbol,
                                  const indexer::SnapshotPtr& snap, const std::stop_token& stop) {
    std::set<std::uint32_t> out;
    std::set<std::uint32_t> through; // who has a name from another place
    Names moved;                     // those names
    std::optional<Names> names;
    const auto& t = snap->symbols();
    const auto& g = snap->graph();
    for (const auto& document : unsaved_documents(service, symbol.folder, *snap)) {
        if (!document.file) {
            continue;
        }
        if (!names) {
            names = names_of(symbol);
        }
        const auto file = *document.file;
        const auto& record = snap->files()[file];
        const FileFacts& was = record->extracted->facts();
        const FileFacts& now = document.view->facts(stop);
        // Of a text that has no language nothing is handed on, whatever its file did.
        const bool all =
            document.view->language() == nullptr || hands_on_imports(*document.view, now.language);
        for (const auto& name : *names) {
            // Who took one from here that was not there has no proof of it to lose.
            const auto before = handed_on(was, name, all);
            auto since = handed_on(now, name, all);
            if (before.contains(kItself) && !since.contains(kItself) &&
                std::ranges::any_of(snap->rows_of_file(file), [&](Row row) {
                    return t.name(row) == name && !gone(*document.view, *snap, row, stop);
                })) {
                since.insert(kItself); // it is there by the name that it was given by hand
            }
            if (!before.empty() &&
                (before != since ||
                 (now.language == "python" && says_it_in_another_order(was, now, name)))) {
                through.insert(file);
                moved.insert(name);
                add_other_names(was, moved);
                add_other_names(now, moved);
            }
        }
        for (const Row row : snap->rows_of_file(file)) {
            if (!names->contains(t.name(row)) || !gone(*document.view, *snap, row, stop)) {
                continue;
            }
            const auto node = snap->row_node(row);
            if (node == indexer::kNoIndex || g.entity(node).size() > 1) {
                continue; // a header declares it still, and who includes that means it
            }
            for (const auto& e : g.in(node)) {
                if (const auto user = g.ref(e.node).file; user != file) {
                    out.insert(user);
                }
            }
        }
    }
    if (!through.empty()) {
        const auto changed = through;
        // What moved may be the symbol itself: a file may know that by another name alone.
        const bool itself = moved.contains(symbol.name);
        add_importers(*snap, through);
        const auto writes = [&](std::uint32_t file, std::string_view name) {
            const auto& record = *snap->files()[file];
            return !record.is_config() &&
                   analysis::extract::may_have(record.extracted->beside().words, name);
        };
        const auto writes_moved = [&](std::uint32_t file) {
            return std::ranges::any_of(moved,
                                       [&](const std::string& name) { return writes(file, name); });
        };
        // Until none of them calls it otherwise: `Q` of a relay is `R` of the next.
        for (bool more = true; more;) {
            more = false;
            for (const auto file : through) {
                more = (writes_moved(file) &&
                        add_other_names(snap->files()[file]->extracted->surface(), moved)) ||
                       more;
            }
        }
        for (const auto file : through) {
            if (!changed.contains(file) && (itself || writes(file, symbol.name)) &&
                writes_moved(file)) {
                out.insert(file);
            }
        }
    }
    if (const auto own = out.empty() ? std::nullopt : file_of(service, symbol, *snap)) {
        out.erase(*own);
    }
    return out;
}

std::vector<Unsaved> as_new(Service& service, const FolderPtr& folder,
                            const indexer::SnapshotPtr& snap,
                            const std::set<std::uint32_t>& files) {
    std::vector<Unsaved> out;
    for (const auto file : files) {
        const auto& path = snap->files()[file]->path;
        auto view = source_view(service, {folder, path, snap, file}, path);
        if (view && view->language() != nullptr) {
            out.push_back({std::move(view), path, std::nullopt});
        }
    }
    return out;
}

} // namespace ulsp::lsp::detail
