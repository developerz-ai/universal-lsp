#include "lsp/other_folders.hpp"

#include "analysis/extract/code_words.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/unread_files.hpp"
#include "index/name_syntax.hpp"
#include "index/single_refs.hpp"
#include "lsp/ends.hpp"
#include "lsp/other_names.hpp"
#include "lsp/rename_family.hpp"
#include "lsp/rename_local.hpp"
#include "lsp/rename_modules.hpp"
#include "lsp/rename_refusals.hpp"
#include "lsp/renamed_here.hpp"
#include "lsp/type_imports.hpp"
#include "lsp/unsaved_documents.hpp"
#include "lsp/workspace_edit.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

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
            if (is_here && !member && imports.bound_count[i] == 0 && imports.reexport[i] != 0) {
                // `export * from`: nothing is bound here, and all of it handed on.
                const auto has = here.has(from, spec, name);
                if (has != Has::another && has != Has::nothing) {
                    named_ = named_ ? named_ : std::optional(imports.range[i].start_line);
                }
            }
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
        const auto name = identifier_in(view->text(), facts_.refs.range[ref].bytes,
                                        facts_.written(ref)); // not the whole of `door.total()`
        const auto before = std::string_view(view->text()).substr(0, name.begin);
        const auto* use = names->at(static_cast<std::uint32_t>(before.rfind(bound)));
        if (use == nullptr || use->name != bound) {
            return false;
        }
        if (use->variable == analysis::parse::LocalNames::kNoVariable) {
            return true; // no variable of the file: the import's
        }
        const auto declared = names->variables()[use->variable].position;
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
                languages.family(record.extracted->summary().language) != family) {
                continue;
            }
            const auto& words = record.extracted->beside().words;
            if (!analysis::extract::may_have(words, symbol.name) &&
                (member || !here->may_hand_on(record.extracted->summary().language, words))) {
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
