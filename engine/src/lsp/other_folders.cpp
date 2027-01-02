#include "lsp/other_folders.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/resolve/project_config.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/unread_files.hpp"
#include "index/name_syntax.hpp"
#include "index/single_refs.hpp"
#include "lsp/ends.hpp"
#include "lsp/imported.hpp"
#include "lsp/module_exports.hpp"
#include "lsp/other_names.hpp"
#include "lsp/rename_refusals.hpp"
#include "lsp/unsaved_documents.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

namespace fs = std::filesystem;

/// Whether a module is of a folder.
enum class Leads : std::uint8_t { away, perhaps, there };

/// The folder that has the symbols.
class Here {
public:
    Here(Service& service, const std::vector<Symbol>& symbols, const indexer::SnapshotPtr& own,
         std::stop_token stop)
        : service_(service), folders_(service.folders()), symbols_(symbols), snap_(own),
          stop_(std::move(stop)), folder_(symbols.front().folder),
          packages_(folder_->root.string()) {
        const indexer::IndexSnapshot& snap = *snap_;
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
        if (is_relative(spec)) {
            const auto path = place_of(folder, importer, spec);
            // `../../shop` is the folder itself, whose index.ts or package.json says the rest.
            const auto hit = folders_.locate(path);
            return path == folder_->root || (hit && hit->folder == folder_) ? Leads::there
                                                                            : Leads::away;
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

    /// Whether the module `spec` of a script, which leads here, has something else as its `name`:
    /// a definition of its own, and not one of the symbols handed on.
    bool has_another(const Folder& folder, std::string_view importer, std::string_view spec,
                     std::string_view name) const {
        const auto hit =
            is_relative(spec) ? folders_.locate(place_of(folder, importer, spec)) : std::nullopt;
        if (!hit || hit->folder != folder_ || hit->relative.empty()) {
            return false;
        }
        // As a file beside it would write it.
        const auto cut = hit->relative.rfind('/') + 1; // npos + 1 is 0
        const Context beside{folder_, hit->relative.substr(0, cut) + "importer.ts", snap_,
                             std::nullopt};
        const auto its =
            exported_by(service_, beside, "./" + hit->relative.substr(cut), name, stop_).targets;
        return !its.empty() && std::ranges::none_of(its, [&](const Symbol& each) {
            return std::ranges::any_of(
                symbols_, [&](const Symbol& symbol) { return same_definition(each, symbol); });
        });
    }

private:
    static bool is_relative(std::string_view spec) {
        return spec == "." || spec == ".." || spec.starts_with("./") || spec.starts_with("../");
    }

    static fs::path place_of(const Folder& folder, std::string_view importer,
                             std::string_view spec) {
        const auto from = (folder.root / core::path_from_utf8(importer)).parent_path();
        auto path = (from / core::path_from_utf8(spec)).lexically_normal();
        return path.has_filename() ? path : path.parent_path(); // `../../shop/`
    }

    Service& service_;
    const Folders& folders_;
    const std::vector<Symbol>& symbols_;
    indexer::SnapshotPtr snap_;
    std::stop_token stop_;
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

/// The names that the imports of a file bind, for who asks about `name` of `here`.
class Taken {
public:
    Taken(const Here& here, const Importer& from, std::string_view name) : facts_(from.facts) {
        const auto& imports = facts_.imports;
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            const auto spec = facts_.str(imports.spec[i]);
            const auto leads = here.leads(from.folder, from.path, spec);
            const bool is_here =
                leads == Leads::there || (leads == Leads::perhaps && !is_its_own(from, spec));
            from_here_ = from_here_ || is_here;
            for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
                const auto at = imports.first_bound[i] + k;
                const auto bound = facts_.str(imports.bound_names[at]);
                const auto original = at < imports.exported_names.size()
                                          ? facts_.str(imports.exported_names[at])
                                          : std::string_view{};
                all_ = all_ || (is_here && bound == "*");
                const bool takes_it = is_here && (original.empty() ? bound : original) == name &&
                                      !(script(facts_.language) &&
                                        here.has_another(from.folder, from.path, spec, name));
                if (takes_it) {
                    named_ = named_ ? named_ : std::optional(imports.range[i].start_line);
                } else if (bound == name) { // `stow as total`, or a library's
                    others_.push_back(imports.bound_visible[at]);
                }
            }
        }
    }

    bool from_here() const { return from_here_; }

    /// The line of the import that takes it by its name.
    const std::optional<std::uint32_t>& named() const { return named_; }

    /// Whether the name at reference `ref`, which writes it, is what an import of something else
    /// binds there. Python's `from till import *` below that one binds it again.
    bool is_other(std::uint32_t ref) const {
        const auto at = facts_.refs.range[ref].bytes;
        return !all_ && facts_.refs.receiver[ref].length == 0 &&
               std::ranges::any_of(others_, [&](const analysis::extract::Span& seen) {
                   return seen.empty() || (seen.begin <= at.begin && at.end <= seen.end);
               });
    }

private:
    const FileFacts& facts_;
    bool from_here_ = false;
    bool all_ = false; // that a module of `here` has
    std::optional<std::uint32_t> named_;
    std::vector<analysis::extract::Span> others_; // where they are seen
};

/// The line, 0-based, on which `from` takes `name` from `here`: of the import that names it, or
/// else of the first place that `open` says is not explained.
template <class Open>
std::optional<std::uint32_t> taken(const Here& here, const Importer& from, std::string_view name,
                                   const Open& open) {
    const FileFacts& facts = from.facts;
    const Taken imports(here, from, name);
    if (imports.named()) {
        return imports.named();
    }
    for (std::uint32_t r = 0; imports.from_here() && r < facts.refs.size(); ++r) {
        if (facts.written(r) == name && !imports.is_other(r) && open(r)) {
            return facts.refs.range[r].start_line;
        }
    }
    return std::nullopt;
}

/// While something of `folder`, whose index is `snap`, cannot be read, and may be of `family`: what
/// is in it takes the name, or does not.
void refuse_unreadable(const Folder& folder, const indexer::IndexSnapshot& snap,
                       std::string_view family, const std::string& name) {
    const auto& all = snap.status().unreadable;
    if (all == nullptr) {
        return;
    }
    const auto& languages = snap.languages();
    std::string list;
    std::size_t count = 0;
    for (const auto& [path, reason, language] : *all) {
        const bool may = language.empty() || languages.family(language) == family; // "": who knows
        if (may && ++count <= uses_named) {
            list += count == 1 ? "" : ", ";
            list += path;
            list += ": ";
            list += reason;
        }
    }
    if (count != 0) {
        refuse("rename of `" + name + "` refused: " + std::to_string(count) + " path(s) of " +
                   folder.uri + " cannot be read, and may take the name from this folder (" + list +
                   (count > uses_named ? ", ..." : "") + "); nothing was changed",
               "make it readable, or leave it out (`exclude` under [index] in that folder's "
               "ulsp.toml)");
    }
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
        service.refuse_lost({folder});
        const auto lacks = folder->lacks_after_catching_up(stop);
        const auto snap = lacks.empty() ? folder->snapshot(stop) : nullptr;
        if (!snap) {
            refuse("rename of `" + symbol.name + "` refused: whether " + folder->uri +
                       " uses it is not known, for its index is not complete (" + lacks +
                       "); nothing was changed",
                   "ask again shortly, or wait with ulsp/settle");
        }
        if (!here) {
            here.emplace(service, symbols, own, stop);
        }
        const auto& languages = snap->languages();
        const auto family = languages.family(language);
        refuse_unreadable(*folder, *snap, family, symbol.name);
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
            if (!may_use(document.view->text(), symbol.name, language)) {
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
            indexer::ProvenOf proven(*snap, f, symbol.name);
            add(record.path, taken(*here, {*folder, *snap, record.path, f, facts}, symbol.name,
                                   [&](std::uint32_t ref) {
                                       return proven.of(ref, facts.refs.enclosing[ref]).empty();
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
