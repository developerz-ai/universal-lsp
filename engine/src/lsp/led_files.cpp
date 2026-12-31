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

using From = std::set<std::pair<std::string_view, std::string_view>>;

constexpr std::pair<std::string_view, std::string_view> kItself{};

/// Where a file has the `name` from that it hands on to who imports it: the module of an import and
/// what that calls it, or itself, which is no module. `all`: whatever it imports it hands on.
From from(const FileFacts& facts, std::string_view name, bool all) {
    From out;
    const auto& imports = facts.imports;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        if (!all && imports.reexport[i] == 0) {
            continue;
        }
        const auto spec = facts.str(imports.spec[i]);
        if (spec.ends_with('*') || (imports.bound_count[i] == 0 && imports.reexport[i] != 0)) {
            out.emplace(spec, "*");
        }
        for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
            const auto at = imports.first_bound[i] + k;
            const auto bound = facts.str(imports.bound_names[at]);
            if (bound == name || bound == "*" || bound == ".") {
                out.emplace(spec, at < imports.exported_names.size()
                                      ? facts.str(imports.exported_names[at])
                                      : std::string_view{});
            }
        }
    }
    const auto& defs = facts.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        const auto parent = defs.parent[d];
        if (facts.str(defs.name[d]) == name &&
            (parent == kNone || defs.kind[parent] == DefKind::module)) {
            out.insert(kItself);
        }
    }
    return out;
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

/// Whether the document `view` has definition `def` of `record` no more, by whatever name.
bool gone(const DocView& view, const indexer::RecordPtr& record, std::uint32_t def,
          const std::stop_token& stop) {
    const auto renamed = view.renamed(record, stop);
    return !renamed->now.contains(def) &&
           std::ranges::none_of(renamed->called_before,
                                [&](const auto& each) { return each.second == def; });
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

} // namespace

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
        const bool all = hands_on_imports(*document.view, now.language);
        for (const auto& name : *names) {
            // Who took one from here that was not there has no proof of it to lose.
            const auto before = from(was, name, all);
            auto since = from(now, name, all);
            if (before.contains(kItself) && !since.contains(kItself) &&
                std::ranges::any_of(snap->rows_of_file(file), [&](Row row) {
                    return t.name(row) == name &&
                           !gone(*document.view, record, snap->row_def(row), stop);
                })) {
                since.insert(kItself); // it is there by the name that it was given by hand
            }
            if (!before.empty() && before != since) {
                through.insert(file);
                moved.insert(name);
            }
        }
        for (const Row row : snap->rows_of_file(file)) {
            if (!names->contains(t.name(row)) ||
                !gone(*document.view, record, snap->row_def(row), stop)) {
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
        add_importers(*snap, through);
        for (const auto file : through) {
            const auto& record = *snap->files()[file];
            const auto writes = [&](std::string_view name) {
                return analysis::extract::may_have(record.extracted->beside().words, name);
            };
            if (!changed.contains(file) && !record.is_config() && writes(symbol.name) &&
                std::ranges::any_of(moved, writes)) {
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
