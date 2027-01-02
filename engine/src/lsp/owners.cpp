#include "lsp/owners.hpp"

#include "engine/core/error.hpp"
#include "engine/index/queries.hpp"
#include "index/name_subject.hpp"
#include "lsp/import_names.hpp"
#include "lsp/imported_python.hpp"
#include "lsp/unsaved_documents.hpp"

#include <algorithm>
#include <cstdint>
#include <set>
#include <span>
#include <string>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::DefKind;
using analysis::extract::UnseenNames;
using analysis::graph::EdgeKind;

bool function_kind(DefKind kind) {
    return analysis::extract::callable(kind);
}

} // namespace

bool spells(std::string_view path, std::string_view qualified) {
    while (!path.empty()) {
        if (qualified.empty() || take_last(path) != take_last(qualified)) {
            return false;
        }
    }
    return true;
}

bool Owners::type_kind(DefKind kind) noexcept {
    return analysis::extract::owns_members(kind);
}

Owners::Owners(Service& service, ViewPtr view, Context ctx, std::stop_token stop)
    : service_(service), ctx_(std::move(ctx)), stop_(std::move(stop)),
      here_{&view->facts(stop_), ctx_.file, std::move(view)} {}

const analysis::extract::ExtractionRules* Owners::rules(const Source& in) const {
    const auto* language = here_.view->registry().find(in.facts->language);
    return language == nullptr ? nullptr : &language->rules();
}

bool Owners::rewritten(const Source& in) const {
    return in.view != nullptr &&
           (!ctx_.snap || !in.file || ctx_.snap->files()[*in.file]->content != in.view->content());
}

Source Owners::source(std::uint32_t file) {
    if (here_.file == file) {
        return here_;
    }
    if (const auto known = sources_.find(file); known != sources_.end()) {
        return known->second;
    }
    const auto& record = ctx_.snap->files()[file];
    Source out{&record->extracted->facts(), file, nullptr};
    if (auto open = open_view(service_, *ctx_.folder, record->path)) {
        out = {&open->facts(stop_), file, open};
    }
    return sources_.emplace(file, std::move(out)).first->second;
}

std::optional<Declared> Owners::declared(Row row) {
    const Source in = source(ctx_.snap->row_file(row));
    const auto def =
        in.view == nullptr ? ctx_.snap->row_def(row) : live_def(*ctx_.snap, row, *in.view, stop_);
    return def == kNone ? std::nullopt : std::optional(Declared{in, def});
}

std::optional<Declared> Owners::declared(const Symbol& symbol) {
    if (symbol.row != kNoRow) {
        return declared(symbol.row);
    }
    if (symbol.view == nullptr || symbol.def == kNone) {
        return std::nullopt; // a module, or what has no name
    }
    const auto& path = symbol.view->path();
    const auto hit = path ? service_.folders().locate(*path) : std::nullopt;
    const auto file =
        hit && hit->folder == ctx_.folder ? ctx_.snap->file_index(hit->relative) : std::nullopt;
    return Declared{{&symbol.view->facts(stop_), file, symbol.view}, symbol.def};
}

std::optional<Declared> Owners::around(const Source& in, std::uint32_t def) {
    while (def != kNone && !type_kind(in.facts->defs.kind[def])) {
        def = in.facts->defs.parent[def];
    }
    return def == kNone ? std::nullopt : std::optional(Declared{in, def});
}

std::optional<Declared> Owners::lookup(std::string_view path, const Source& from, Wanted wanted) {
    auto rest = path;
    auto name = take_last(rest);
    if (name.empty()) {
        return std::nullopt;
    }
    const FileFacts& facts = *from.facts;
    if (const auto there = facts.language == "python" ? written_in(from) : std::nullopt;
        there && python_value(service_, *there, facts, first_of(path), stop_)) {
        return std::nullopt; // whatever class has the name, this is not for certain that one
    }
    std::optional<std::uint32_t> own;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.str(facts.defs.name[d]) == name && wanted(facts.defs.kind[d]) &&
            spells(path, facts.str(facts.defs.qualified_name[d]))) {
            if (own) {
                return std::nullopt;
            }
            own = d;
        }
    }
    // In a text that the index has not, whose edges would tell.
    const auto given =
        name == path && rewritten(from) ? givers(facts, name) : std::vector<std::uint32_t>{};
    if (own && facts.language == "python" && facts.defs.parent[*own] == kNone && !given.empty()) {
        return std::nullopt; // the import's, or below that the file's own
    }
    if (own) {
        return Declared{from, *own};
    }
    if (!ctx_.snap) {
        return std::nullopt;
    }
    // An import brought it when its edges were found, and the text has none that does.
    const auto gone = [&](std::string_view first) {
        return rewritten(from) && from.file && !ctx_.snap->files()[*from.file]->is_config() &&
               !binding(facts, first) &&
               binding(ctx_.snap->files()[*from.file]->extracted->surface(), first);
    };
    // `shop` of `shop.Till` is from elsewhere than then. In Java that is a package, which needs no
    // import.
    bool moved =
        (name == path || !indexer::says_whole_names(facts.language)) && gone(first_of(path));
    if (name != path && rewritten(from)) {
        const auto first = first_of(path);
        if (auto its = behind_import(first, path, from, wanted)) {
            return its;
        }
        const auto taken_from = binding(facts, first);
        moved = moved || (taken_from && (givers(facts, first).size() > 1 ||
                                         !stands(*ctx_.snap, from, first, *taken_from)));
        const auto& names = facts.defs.name;
        if (taken_from && (binding(facts, name) || std::ranges::any_of(names, [&](auto each) {
                               return facts.str(each) == name;
                           }))) {
            return std::nullopt; // the edges may be of that one: a `Till` beside `shop.Till`
        }
    }
    // Of a name that stands alone: `Till` of `shop.Till` is what `shop` has.
    const auto bound = name == path ? binding(facts, name) : std::nullopt;
    // What each of `imports` takes, where that is one alone.
    const auto taken_by =
        [&, spelled = name](std::span<const std::uint32_t> imports) -> std::optional<Declared> {
        std::vector<Declared> found;
        for (const auto import : imports) {
            bool any = false;
            for (const Symbol& each : taken(from, import, spelled)) {
                auto its = declared(each);
                if (!its || !wanted(its->kind())) {
                    continue;
                }
                any = true;
                if (std::ranges::none_of(found, [&](const Declared& other) {
                        return other.in.facts == its->in.facts && other.def == its->def;
                    })) {
                    found.push_back(std::move(*its));
                }
            }
            if (!any) {
                return std::nullopt;
            }
        }
        return found.size() == 1 ? std::optional(std::move(found.front())) : std::nullopt;
    };
    if (given.size() > 1) {
        return taken_by(given);
    }
    if (bound && from.view != nullptr && !stands(*ctx_.snap, from, name, *bound)) {
        return taken_by(std::span(&bound->import, 1));
    }
    if (bound && !bound->original.empty() && bound->original != "default") {
        name = bound->original;
    }
    // What the index proved the name means in that file.
    const auto& snap = *ctx_.snap;
    const auto& graph = snap.graph();
    std::set<Row> rows;
    const auto collect = [&](std::uint32_t node) {
        if (node == indexer::kNoIndex) {
            return;
        }
        for (const auto& edge : graph.out(node)) {
            const auto row = graph.ref(edge.node).row;
            const auto kind = row == indexer::kNoIndex
                                  ? std::nullopt
                                  : analysis::graph::def_kind(snap.symbols().kind[row]);
            if (kind && wanted(*kind) && edge.kind != EdgeKind::contains &&
                indexer::certain(edge) && snap.symbols().name(row) == name) {
                rows.insert(row);
            }
        }
    };
    if (from.file && !moved) {
        collect(snap.file_node(*from.file));
        for (const Row row : snap.rows_of_file(*from.file)) {
            collect(snap.row_node(row));
        }
    }
    // A name the file has not used yet: the only one of the workspace, where a name of
    // another file can be seen without an import.
    const auto* language_rules = rules(from);
    const auto unseen =
        language_rules == nullptr ? UnseenNames::es_module : language_rules->receivers.unseen_names;
    if (rows.empty() && !bound && unseen != UnseenNames::es_module &&
        unseen != UnseenNames::module) {
        for_same_name_rows(snap, name, facts.language, [&](Row row) {
            const auto kind = analysis::graph::def_kind(snap.symbols().kind[row]);
            if (kind && wanted(*kind)) {
                rows.insert(row);
            }
            return rows.size() < 2;
        });
    }
    if (rows.empty() && from.view != nullptr) { // the indexed text used no such name
        if (bound) {
            return taken_by(std::span(&bound->import, 1));
        }
        // `shop.Till` behind `import * as shop`.
        const auto first = first_of(path);
        for (auto& each : first == path ? std::vector<Declared>{} : exported(first, from)) {
            if (each.name() == name && wanted(each.kind())) {
                return std::move(each);
            }
        }
    }
    return rows.size() == 1 ? declared(*rows.begin()) : std::nullopt;
}

std::optional<Declared> Owners::named(std::string_view path, const Source& from) {
    return lookup(path, from, type_kind);
}

std::optional<Declared> Owners::function(std::string_view name, const Source& from) {
    return lookup(name, from, function_kind);
}

std::vector<Declared> Owners::members(const Declared& owner) {
    if (stop_.stop_requested()) { // whoever walks a line of types comes here for each
        throw core::Cancelled("lsp::Owners::members", "stopped while types were read", "none");
    }
    std::vector<Declared> out;
    const auto* language_rules = rules(owner.in);
    const std::string prefix = std::string(owner.qualified()) +
                               (language_rules == nullptr ? "." : language_rules->qualifier);
    const auto add = [&](const Source& in) {
        const auto& defs = in.facts->defs;
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            const auto qualified = in.facts->str(defs.qualified_name[d]);
            const bool own = defs.kind[d] != DefKind::section && defs.kind[d] != DefKind::route;
            if (own && qualified.starts_with(prefix) &&
                qualified.substr(prefix.size()) == in.facts->str(defs.name[d])) {
                out.push_back({in, d});
            }
        }
    };
    add(owner.in);
    // `func (s *Store) Get()` may be in any file of the package; a C# class and a Swift
    // type have parts and extensions.
    const auto unseen = language_rules == nullptr ? UnseenNames::candidates
                                                  : language_rules->receivers.unseen_names;
    const bool spread = language_rules != nullptr && (language_rules->receivers.directory_package ||
                                                      unseen == UnseenNames::namespace_);
    const auto there = spread && ctx_.snap ? written_in(owner.in) : std::nullopt;
    if (!there) {
        return out;
    }
    const auto& files = ctx_.snap->files();
    const auto package = directory_of(there->relative);
    for (std::uint32_t f = 0; f < files.size(); ++f) {
        if (owner.in.file != f && !files[f]->is_config() &&
            directory_of(files[f]->path) == package &&
            files[f]->extracted->summary().language == owner.in.facts->language) {
            add(source(f));
        }
    }
    for (const auto& document : unsaved_documents(service_, ctx_.folder, *ctx_.snap)) {
        const bool its_own = document.relative == there->relative;
        if (!document.file && !its_own && directory_of(document.relative) == package &&
            document.view->language()->id() == owner.in.facts->language) {
            add({&document.view->facts(stop_), std::nullopt, document.view});
        }
    }
    return out;
}

std::vector<Declared> Owners::bases(const Declared& owner) {
    std::vector<Declared> out;
    const auto& refs = owner.in.facts->refs;
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (refs.context[r] != analysis::extract::RefContext::inherit ||
            refs.enclosing[r] != owner.def) {
            continue;
        }
        if (auto its = base(owner.in, r)) {
            out.push_back(std::move(*its));
        }
    }
    return out;
}

std::optional<Declared> Owners::base(const Source& from, std::uint32_t ref) {
    const auto receiver = from.facts->str(from.facts->refs.receiver[ref]);
    const auto name = from.facts->str(from.facts->refs.name[ref]);
    return named(receiver.empty() ? std::string(name)
                                  : std::string(receiver) + "." + std::string(name),
                 from);
}

Symbol Owners::symbol(const Declared& found) {
    const Source& in = found.in;
    const Row row = !ctx_.snap || !in.file ? kNoRow
                    : in.view != nullptr
                        ? indexed_row(*ctx_.snap, *in.file, *in.view, found.def, stop_)
                        : indexed_row(*ctx_.snap, *in.file, *in.facts, found.def);
    if (row != kNoRow) {
        return symbol_for_row(service_, ctx_.folder, ctx_.snap, row, true, stop_);
    }
    return {ctx_.folder, nullptr, kNoRow, in.view, found.def, true, std::string(found.name())};
}

} // namespace ulsp::lsp::detail
