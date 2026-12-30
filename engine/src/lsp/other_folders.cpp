#include "lsp/other_folders.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/resolve/project_config.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/index/queries.hpp"
#include "index/name_syntax.hpp"
#include "lsp/rename_refusals.hpp"
#include "lsp/unsaved_documents.hpp"
#include "lsp/unsaved_uses.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

namespace fs = std::filesystem;

/// Whether a module is of a folder.
enum class Leads : std::uint8_t { away, perhaps, there };

/// The folder that has the symbols.
class Here {
public:
    Here(Service& service, const std::vector<Symbol>& symbols, const indexer::IndexSnapshot& snap)
        : folders_(service.folders()), folder_(symbols.front().folder),
          packages_(folder_->root.string()) {
        for (const auto& record : snap.files()) {
            if (record->is_config()) {
                (void)packages_.set(record->path, record->config);
            }
        }
        names_.insert(core::path_to_utf8(folder_->root.filename()));
        for (const Symbol& symbol : symbols) {
            const auto& path = symbol.view ? symbol.view->path() : std::nullopt;
            const auto hit = path ? folders_.locate(*path) : std::nullopt;
            const std::string relative = hit ? hit->relative
                                         : symbol.row != kNoRow
                                             ? snap.files()[snap.row_file(symbol.row)]->path
                                             : std::string();
            for (const auto& part : core::path_from_utf8(relative)) {
                names_.insert(core::path_to_utf8(part.stem()));
            }
        }
    }

    /// Of module `spec`, as the file `importer` of `folder` writes it.
    Leads leads(const Folder& folder, std::string_view importer, std::string_view spec) const {
        if (spec.starts_with("./") || spec.starts_with("../")) {
            const auto from = (folder.root / core::path_from_utf8(importer)).parent_path();
            const auto hit =
                folders_.locate((from / core::path_from_utf8(spec)).lexically_normal());
            return hit && hit->folder == folder_ ? Leads::there : Leads::away;
        }
        // `@shop/desk` of `@shop/desk/till`.
        const auto first = spec.find('/');
        const auto end = spec.starts_with('@') && first != std::string_view::npos
                             ? spec.find('/', first + 1)
                             : first;
        if (packages_.package_named(spec.substr(0, end)) != nullptr) {
            return Leads::there;
        }
        return std::ranges::any_of(names_,
                                   [&](const std::string& name) {
                                       return !name.empty() && indexer::has_word(spec, name);
                                   })
                   ? Leads::perhaps
                   : Leads::away;
    }

private:
    const Folders& folders_;
    FolderPtr folder_;
    analysis::resolve::ProjectConfig packages_;
    std::set<std::string> names_; // of the folder, of their files and of what is around those
};

/// A file of another folder, or an open document of it.
struct Importer {
    const Folder& folder;
    const indexer::IndexSnapshot& snap;
    std::string_view path;
    std::optional<std::uint32_t> file; // in `snap`
    const FileFacts& facts;
};

/// Whether the index of its own folder proves where the module `spec` of `from` is.
bool is_its_own(const Importer& from, std::string_view spec) {
    if (!from.file) {
        return false;
    }
    const auto& graph = from.snap.graph();
    return std::ranges::any_of(graph.out(from.snap.file_node(*from.file)), [&](const auto& edge) {
        const std::string_view path = from.snap.files()[graph.ref(edge.node).file]->path;
        const auto name = path.substr(path.rfind('/') + 1); // npos + 1 is 0
        return edge.kind == analysis::graph::EdgeKind::imports && indexer::certain(edge) &&
               indexer::has_word(spec, name.substr(0, name.find('.')));
    });
}

/// The line, 0-based, on which `from` takes `name` from `here`: of the import that names it, or
/// else of the first place that `open` says is not explained.
template <class Open>
std::optional<std::uint32_t> taken(const Here& here, const Importer& from, std::string_view name,
                                   const Open& open) {
    const FileFacts& facts = from.facts;
    const auto& imports = facts.imports;
    bool from_here = false;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        const auto spec = facts.str(imports.spec[i]);
        const auto leads = here.leads(from.folder, from.path, spec);
        if (leads == Leads::away || (leads == Leads::perhaps && is_its_own(from, spec))) {
            continue;
        }
        from_here = true;
        for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
            const auto at = imports.first_bound[i] + k;
            if (facts.str(imports.bound_names[at]) == name ||
                (at < imports.exported_names.size() &&
                 facts.str(imports.exported_names[at]) == name)) {
                return imports.range[i].start_line;
            }
        }
    }
    for (std::uint32_t r = 0; from_here && r < facts.refs.size(); ++r) {
        if (facts.written(r) == name && open(r)) {
            return facts.refs.range[r].start_line;
        }
    }
    return std::nullopt;
}

} // namespace

void refuse_other_folders(Service& service, const std::vector<Symbol>& symbols,
                          const std::stop_token& stop) {
    const Symbol& symbol = symbols.front();
    const auto folders = service.folders().all();
    const auto own = symbol.folder && folders.size() > 1 ? symbol.folder->snapshot(stop) : nullptr;
    if (!own) {
        return;
    }
    const std::string language = symbol.view ? std::string(symbol.view->facts(stop).language)
                                             : std::string(own->symbols().language(symbol.row));
    std::optional<Here> here;
    std::vector<std::string> places;
    for (const FolderPtr& folder : folders) {
        if (folder == symbol.folder || (folder->peek() == nullptr && !folder->trouble().empty())) {
            continue; // what is wrong with it was shown, and it has no index
        }
        const auto lacks = folder->lacks_after_catching_up(stop);
        const auto snap = lacks.empty() ? folder->snapshot(stop) : nullptr;
        if (!snap) {
            refuse("rename of `" + symbol.name + "` refused: whether " + folder->uri +
                       " uses it is not known, for its index is not complete (" + lacks +
                       "); nothing was changed",
                   "ask again shortly, or wait with ulsp/settle");
        }
        if (!here) {
            here.emplace(service, symbols, *own);
        }
        const auto& languages = snap->languages();
        const auto family = languages.family(language);
        const auto add = [&](const std::string& path, std::optional<std::uint32_t> line) {
            if (line) {
                places.push_back(service.uri_for(*folder, path) + ":" + std::to_string(*line + 1));
            }
        };
        std::set<std::uint32_t> shown;
        for (const auto& document : unsaved_documents(service, folder, *snap, language)) {
            if (document.file) {
                shown.insert(*document.file);
            }
            if (document.view->text().find(symbol.name) == std::string::npos) {
                continue;
            }
            Asked ask = asked_of(service, folder, snap, document, stop);
            add(document.relative,
                taken(*here, {*folder, *snap, document.relative, document.file, ask.facts},
                      symbol.name, [&](std::uint32_t ref) {
                          return std::ranges::none_of(resolve(ask, ask.cursor(ref)),
                                                      &Symbol::certain);
                      }));
        }
        for (std::uint32_t f = 0; f < snap->files().size(); ++f) {
            const auto& record = *snap->files()[f];
            if (record.is_config() || shown.contains(f) ||
                languages.family(record.extracted->summary().language) != family ||
                !analysis::extract::may_have(record.extracted->beside().words, symbol.name)) {
                continue;
            }
            const FileFacts& facts = record.extracted->facts();
            add(record.path, taken(*here, {*folder, *snap, record.path, f, facts}, symbol.name,
                                   [&](std::uint32_t ref) {
                                       return !proven_to_mean(*snap, f, facts.refs.enclosing[ref],
                                                              symbol.name);
                                   }));
        }
    }
    if (places.empty()) {
        return;
    }
    std::string list;
    for (std::size_t i = 0; i < places.size() && i < uses_named; ++i) {
        list += (i == 0 ? "" : ", ") + places[i];
    }
    refuse("rename of `" + symbol.name + "` refused: " + std::to_string(places.size()) +
               " file(s) of another folder of the workspace take the name from this one (" + list +
               (places.size() > uses_named ? ", ..." : "") +
               "), and a rename is of one folder; nothing was changed",
           "open the folder that has both, or edit those files by hand first");
}

} // namespace ulsp::lsp::detail
