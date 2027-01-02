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
#include "lsp/rename_family.hpp"
#include "lsp/rename_local.hpp"
#include "lsp/rename_modules.hpp"
#include "lsp/rename_refusals.hpp"
#include "lsp/type_imports.hpp"
#include "lsp/unsaved_documents.hpp"
#include "lsp/workspace_edit.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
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

/// What a module of it has by a name: `ours`, and `exported` where it says so at the declaration,
/// so that it is called otherwise there once that is.
enum class Has : std::uint8_t { untold, nothing, another, ours, exported };

/// Whether every file of a package or a namespace, wherever it is, has what that declares by the
/// bare name. Of Go a package is a directory.
bool spans_folders(std::string_view language) {
    constexpr std::array<std::string_view, 5> those{"java", "kotlin", "scala", "csharp", "php"};
    return std::ranges::find(those, language) != those.end();
}

/// A file of another folder, or an open document of it.
struct Importer {
    const Folder& folder;
    const indexer::IndexSnapshot& snap;
    std::string_view path;
    std::optional<std::uint32_t> file; // in `snap`
    const FileFacts& facts;
    std::function<ViewPtr()> view;
    std::function<bool(std::uint32_t ref)> open; // whether nothing explains it
};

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
            const FileFacts& facts =
                symbol.view ? symbol.view->facts(stop_)
                            : snap.files()[snap.row_file(symbol.row)]->extracted->surface();
            if (spans_folders(facts.language) && !facts.package.empty()) {
                shared_.insert(facts.package);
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
        if (std::ranges::any_of(shared_, [&](const std::string& package) {
                return spec.starts_with(package); // `using Acme;`, `import acme.Till;`
            })) {
            return Leads::perhaps;
        }
        return std::ranges::any_of(names_,
                                   [&](const std::string& name) {
                                       return !name.empty() && indexer::has_word(spec, name);
                                   })
                   ? Leads::perhaps
                   : Leads::away;
    }

    /// Whether what `facts` are of is in the package of a symbol, or writes the folder's name for a
    /// crate: `shop::total()`. It needs no import.
    bool sees_it(const FileFacts& facts) const {
        if (shared_.contains(facts.package)) {
            return true;
        }
        auto crate = core::path_to_utf8(folder_->root.filename());
        std::ranges::replace(crate, '-', '_');
        for (std::uint32_t r = 0; facts.language == "rust" && r < facts.refs.size(); ++r) {
            const auto path = facts.str(facts.refs.receiver[r]);
            if (facts.refs.receiver_is_path[r] != 0 && path.substr(0, path.find(':')) == crate) {
                return true;
            }
        }
        return false;
    }

    /// What the module `spec`, which leads here, has by `name`.
    Has has(const Importer& from, std::string_view spec, std::string_view name) const;

private:
    Has script_has(const Folder& folder, std::string_view importer, std::string_view spec,
                   std::string_view name) const {
        const auto hit =
            is_relative(spec) ? folders_.locate(place_of(folder, importer, spec)) : std::nullopt;
        if (!hit || hit->folder != folder_ || hit->relative.empty()) {
            return Has::untold;
        }
        // As a file beside it would write it.
        const auto cut = hit->relative.rfind('/') + 1; // npos + 1 is 0
        const Context beside{folder_, hit->relative.substr(0, cut) + "importer.ts", snap_,
                             std::nullopt};
        const auto own = "./" + hit->relative.substr(cut);
        const auto its = exported_by(service_, beside, own, name, stop_).targets;
        if (its.empty()) {
            return module_itself(service_, beside, own, stop_) ? Has::nothing : Has::untold;
        }
        const auto ours = std::ranges::count_if(its, [&](const Symbol& each) {
            return std::ranges::any_of(
                symbols_, [&](const Symbol& symbol) { return same_definition(each, symbol); });
        });
        const std::string_view spelled = own;
        const auto files = module_files(service_, beside, std::span(&spelled, 1), stop_);
        const auto module = source_view(service_, beside, files.front());
        return ours == 0 ? Has::another
               : std::cmp_equal(ours, its.size()) && module && exports_by_its_name(*module, name)
                   ? Has::exported
                   : Has::ours;
    }

    /// Of Python's `shop.desk`: where it is a file of this folder at all it is one whose path ends
    /// so, or that the path from a root outside of it ends in.
    Has python_has(std::string_view spec, std::string_view name) const {
        const auto ends_in = [](std::string_view whole, std::string_view end) {
            return whole.ends_with(end) &&
                   (whole.size() == end.size() || whole[whole.size() - end.size() - 1] == '.');
        };
        const auto root = core::path_to_utf8(folder_->root.filename());
        auto out = Has::untold;
        for (const auto& record : snap_->files()) {
            if (record->is_config() || record->language() != "python") {
                continue;
            }
            std::string path = root + "/" + record->path.substr(0, record->path.rfind('.'));
            path.resize(path.size() - (path.ends_with("/__init__") ? 9U : 0U));
            std::ranges::replace(path, '/', '.');
            if (!ends_in(path, spec) && !ends_in(spec, path)) {
                continue;
            }
            const auto open = open_view(service_, *folder_, record->path);
            const FileFacts& facts = open ? open->facts(stop_) : record->extracted->surface();
            const bool ours = std::ranges::any_of(symbols_, [&](const Symbol& symbol) {
                return symbol.row != kNoRow ? snap_->files()[snap_->row_file(symbol.row)] == record
                                            : symbol.view == open;
            });
            if (ours || !declares_alone(facts, name)) {
                return Has::untold;
            }
            out = Has::another;
        }
        return out;
    }

    /// Whether `name` is a definition of the file itself, and no import binds it, a star neither.
    static bool declares_alone(const FileFacts& facts, std::string_view name) {
        const auto& defs = facts.defs;
        bool declared = false;
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            declared = declared || (defs.parent[d] == kNone && facts.str(defs.name[d]) == name);
        }
        return declared && std::ranges::none_of(facts.imports.bound_names, [&](const auto& bound) {
                   return facts.str(bound) == name || facts.str(bound) == "*";
               });
    }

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
    std::set<std::string> names_;  // of the folder, of their files and of what is around those
    std::set<std::string> shared_; // the packages that they are of, of which others may be too
};

Has Here::has(const Importer& from, std::string_view spec, std::string_view name) const {
    return script(from.facts.language)       ? script_has(from.folder, from.path, spec, name)
           : from.facts.language == "python" ? python_has(spec, name)
                                             : Has::untold;
}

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

/// The names that the imports of a file bind, for who asks about `name` of `here`. `member`: it is
/// one of a type, which no import takes.
class Taken {
public:
    Taken(const Here& here, const Importer& from, std::string_view name, bool member)
        : facts_(from.facts), from_here_(here.sees_it(from.facts)) {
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
                // `export * from`, and Python's star, which hands on what it brings.
                const bool whole = bound == "*" || original == analysis::extract::kWholeModule;
                const bool hands_on =
                    whole && !member && (bound == "*" || imports.reexport[i] != 0);
                const bool asks =
                    is_here && (hands_on || (original.empty() ? bound : original) == name);
                const auto has =
                    asks || (is_here && whole) ? here.has(from, spec, name) : Has::untold;
                if (has == Has::exported && asks && !whole) {
                    taken_.push_back(imports.range[i].bytes);
                    others_.push_back(imports.bound_visible[at]); // a name of this file from now on
                } else if (asks && has != Has::another && !(hands_on && has == Has::nothing)) {
                    named_ = named_ ? named_ : std::optional(imports.range[i].start_line);
                } else if (bound == name) { // `stow as total`, or a library's
                    others_.push_back(imports.bound_visible[at]);
                } else if (whole && (has == Has::another || has == Has::nothing)) {
                    other_modules_.emplace(bound, imports.range[i].bytes);
                }
            }
        }
    }

    bool from_here() const { return from_here_; }

    /// The line of the import that takes it by its name, or with all that its module has.
    const std::optional<std::uint32_t>& named() const { return named_; }

    /// The statements that take it from the module that exports it by its name.
    const std::vector<analysis::extract::Span>& taken() const { return taken_; }

    /// Whether the name at reference `ref`, which writes it, is what an import of something else
    /// binds there. Python's `from till import *` below that one binds it again.
    bool is_other(std::uint32_t ref) const {
        const auto at = facts_.refs.range[ref].bytes;
        return !all_ && facts_.refs.receiver[ref].length == 0 &&
               std::ranges::any_of(others_, [&](const analysis::extract::Span& seen) {
                   return seen.empty() || (seen.begin <= at.begin && at.end <= seen.end);
               });
    }

    /// Whether it is `door.total`, where `import * as door` is of a module that has another
    /// `total`, and no other `door` stands between them in the text that `shown` gives.
    bool is_of_another(std::uint32_t ref, const std::function<ViewPtr()>& shown,
                       const std::stop_token& stop) const {
        const auto module = other_modules_.find(facts_.str(facts_.refs.receiver[ref]));
        const ViewPtr view = module != other_modules_.end() ? shown() : nullptr;
        const auto* names = view ? view->names(stop) : nullptr;
        if (names == nullptr) {
            return false;
        }
        const auto& [bound, statement] = *module;
        const auto before =
            std::string_view(view->text()).substr(0, facts_.refs.range[ref].bytes.begin);
        const auto* use = names->at(static_cast<std::uint32_t>(before.rfind(bound)));
        const auto declared = use != nullptr && use->name == bound &&
                                      use->variable != analysis::parse::LocalNames::kNoVariable
                                  ? names->variables()[use->variable].position
                                  : kNone;
        return statement.begin <= declared && declared < statement.end;
    }

private:
    const FileFacts& facts_;
    bool from_here_ = false;
    bool all_ = false; // that a module of `here` has
    std::optional<std::uint32_t> named_;
    std::vector<analysis::extract::Span> taken_;
    std::vector<analysis::extract::Span> others_;                       // where they are seen
    std::map<std::string_view, analysis::extract::Span> other_modules_; // their statements
};

/// The line, 0-based, on which `from` takes `name` from `here` in a way that no edit follows: of
/// the import that names it, or else of the first place that is not explained. The edits that
/// follow the others are added to `edits`.
std::optional<std::uint32_t> taken(Places& places, const Here& here, const Importer& from,
                                   const std::string& name, const std::string& new_name,
                                   bool member, std::vector<Edit>& edits,
                                   const std::stop_token& stop) {
    const FileFacts& facts = from.facts;
    const Taken imports(here, from, name, member);
    if (imports.named()) {
        return imports.named();
    }
    for (const auto& statement : imports.taken()) {
        const auto view = from.view();
        auto its =
            view ? taken_as_before(places, view, statement, name, new_name) : std::vector<Edit>{};
        if (its.empty()) {
            return static_cast<std::uint32_t>(
                std::ranges::count(view ? view->text().substr(0, statement.begin) : "", '\n'));
        }
        std::ranges::move(its, std::back_inserter(edits));
    }
    for (std::uint32_t r = 0; imports.from_here() && r < facts.refs.size(); ++r) {
        if (facts.written(r) == name && !imports.is_other(r) && from.open(r) &&
            !imports.is_of_another(r, from.view, stop)) {
            return facts.refs.range[r].start_line;
        }
    }
    return std::nullopt;
}

bool is_a_member(const Symbol& symbol, const indexer::IndexSnapshot& snap,
                 const std::stop_token& stop) {
    if (symbol.view) {
        return symbol.def != kNone &&
               analysis::extract::is_member(symbol.view->facts(stop), symbol.def);
    }
    return analysis::extract::is_member(
        snap.files()[snap.row_file(symbol.row)]->extracted->surface(), snap.row_def(symbol.row));
}

} // namespace

std::vector<Edit> edits_elsewhere(Service& service, Places& texts,
                                  const std::vector<Symbol>& symbols, const std::string& new_name,
                                  const std::stop_token& stop) {
    std::vector<Edit> edits;
    const Symbol& symbol = symbols.front();
    const auto folders = service.folders().all();
    const auto own = symbol.folder && folders.size() > 1 ? symbol.folder->snapshot(stop) : nullptr;
    if (!own) {
        return edits;
    }
    const std::string language = symbol.view ? std::string(symbol.view->facts(stop).language)
                                             : std::string(own->symbols().language(symbol.row));
    const bool member = is_a_member(symbol, *own, stop);
    std::optional<Here> here;
    std::optional<FarKin> kin;
    std::vector<std::string> places;
    std::vector<std::string> beside; // what has the new name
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
            kin.emplace(service, symbols, own, stop);
        }
        const auto& languages = snap->languages();
        const auto family = languages.family(language);
        refuse_unreadable(*folder, *snap, family, symbol.name);
        const auto look = [&](const Importer& from) {
            if (const auto line =
                    taken(texts, *here, from, symbol.name, new_name, member, edits, stop)) {
                places.push_back(service.uri_for(*folder, from.path) + ":" +
                                 std::to_string(*line + 1));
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
            look({*folder, *snap, document.relative, document.file, ask.facts,
                  [&] { return document.view; },
                  [&](std::uint32_t ref) {
                      return std::ranges::none_of(resolve(ask, ask.cursor(ref)), &Symbol::certain);
                  }});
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
            look({*folder, *snap, record.path, f, facts,
                  [&] { return service.documents().view(service.uri_for(*folder, record.path)); },
                  [&](std::uint32_t ref) {
                      return proven.of(ref, facts.refs.enclosing[ref]).empty();
                  }});
        }
        refuse_written_since(service, *folder, *snap, symbol.name, edits);
        std::ranges::move(kin->in(folder, snap, language, symbol.name), std::back_inserter(places));
        std::ranges::move(kin->in(folder, snap, language, new_name), std::back_inserter(beside));
    }
    if (!places.empty()) {
        refuse("rename of `" + symbol.name + "` refused: " + std::to_string(places.size()) +
                   " place(s) in another folder of the workspace have the name from this one, or "
                   "this one from them (" +
                   first_ten(places) + "), and a rename is of one folder; nothing was changed",
               "open the folder that has both, or edit those files by hand first");
    }
    if (!beside.empty()) {
        refuse("rename of `" + symbol.name + "` refused: `" + new_name +
                   "` is something else there already (" + first_ten(beside) +
                   "), in another folder of the workspace, and one of the two would override the "
                   "other; nothing was changed",
               "choose another name, or rename those first");
    }
    return edits;
}

} // namespace ulsp::lsp::detail
