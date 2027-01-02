#include "engine/core/hash.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/reference_sites.hpp"
#include "lsp/compared.hpp"
#include "lsp/ends.hpp"
#include "lsp/led_files.hpp"
#include "lsp/navigation.hpp"
#include "lsp/renamed_defs.hpp"
#include "lsp/type_imports.hpp"
#include "lsp/unsaved.hpp"
#include "lsp/unsaved_documents.hpp"
#include "lsp/unsaved_uses.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <tuple>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::RefContext;
using analysis::extract::Span;

/// Where a local is used in its document: every one of them, proven, but for an import that binds
/// it anew, whose name is the module's: `try: from fast import run` below `def run()`.
void local_sites(Places& places, const Local& local, const FileFacts& facts,
                 std::vector<Site>& out) {
    const auto& imports = facts.imports;
    std::vector<Span> binding;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        const auto bound =
            std::span(imports.bound_names).subspan(imports.first_bound[i], imports.bound_count[i]);
        if (std::ranges::any_of(
                bound, [&](const auto& name) { return facts.str(name) == local.meant().name; })) {
            binding.push_back(imports.range[i].bytes);
        }
    }
    const auto text = places.doc(local.view);
    const auto declared = local.declaration().begin;
    for (const auto* use : local.uses()) {
        if (use->position != declared) {
            const bool anew = std::ranges::any_of(binding, [&](Span statement) {
                return statement.begin <= use->position && use->position < statement.end;
            });
            out.push_back({text, {use->position, use->end()}, !anew, use->write, false});
        }
    }
}

/// Sites the index gave in the file of `own` where the file itself says what the name
/// means: `own`, which has the site already, another variable, or, for a name of no type,
/// a member of some value: Lua's `M.x` is never the file's `local x`.
void leave_to_scopes(const Local& own, const FileFacts& facts, std::vector<Site>& sites) {
    const auto& name = own.meant().name;
    std::set<std::uint32_t> members;
    for (std::uint32_t r = 0; r < facts.refs.size() && !own.of_type; ++r) {
        if (facts.str(facts.refs.name[r]) == name && facts.refs.receiver_is_path[r] == 0 &&
            !facts.str(facts.refs.receiver[r]).empty()) {
            members.insert(identifier_in(own.view->text(), facts.refs.range[r].bytes, name).begin);
        }
    }
    std::erase_if(sites, [&](const Site& site) {
        if (site.text.uri != own.view->uri() || site.declaration) {
            return false;
        }
        const auto* use = own.names->at(site.span.begin);
        return members.contains(site.span.begin) ||
               (use != nullptr && use->position == site.span.begin &&
                use->variable != analysis::parse::LocalNames::kNoVariable);
    });
}

/// `sites` of the index, sorted by file, each where its file's text is still the indexed
/// one: what a changed buffer says there, a stale graph cannot tell.
void unmoved_sites(Places& places, const Symbol& symbol,
                   const std::vector<indexer::ReferenceSite>& sites, std::vector<Site>& out) {
    const indexer::IndexSnapshot& snap = *symbol.snap;
    // Read and compare each file's text once.
    std::optional<std::uint32_t> checked;
    std::optional<Places::Text> current;
    for (const auto& site : sites) {
        if (checked != site.file) {
            checked = site.file;
            const auto& indexed = snap.files()[site.file];
            current = places.file(*symbol.folder, indexed->path);
            if (current && core::hash128(current->locator->text()) != indexed->content) {
                current.reset();
            }
        }
        if (current) {
            analysis::extract::Span span{site.begin, site.end};
            if (!site.as.empty()) { // `new shop.Till(3)`: the name in it
                span = identifier_in(current->locator->text(), span, site.as);
            }
            out.push_back({*current, span, site.certain, site.write, false});
        }
    }
}

/// A parameter's uses from the index: the keyword labels bound to it and, unless its document
/// answered them (`live`), the body's reads. What the label of a call in an edited buffer binds
/// that says itself.
void indexed_parameter_sites(Service& service, Places& places, const Symbol& symbol, bool live,
                             const std::stop_token& stop, std::vector<Site>& out) {
    const indexer::IndexSnapshot& snap = *symbol.snap;
    auto sites = indexer::parameter_sites(snap, {symbol.param_file, symbol.param_indexed});
    if (live) {
        std::erase_if(sites, [](const auto& site) { return !site.keyword; });
    }
    unmoved_sites(places, symbol, sites, out);
    for (const auto& document :
         unsaved_documents(service, symbol.folder, snap,
                           snap.files()[symbol.param_file]->extracted->summary().language)) {
        if (document.view->language() == nullptr) {
            continue;
        }
        Asked ask = asked_of(service, symbol.folder, symbol.snap, document, stop);
        const auto binds_it = [&](const Symbol& each) {
            return each.param_file == symbol.param_file &&
                   each.param_indexed == symbol.param_indexed;
        };
        for (const auto label : ask.facts.refs.keyword_labels) {
            if (ask.facts.written(label) == symbol.name &&
                std::ranges::any_of(resolve_past_locals(ask, ask.cursor(label)), binds_it)) {
                out.push_back({places.doc(document.view), ask.facts.refs.range[label].bytes, true,
                               false, false});
            }
        }
    }
}

/// The files of the index that an editor has another text of, one that writes the symbol's name.
/// Those that it has not are unsaved_uses()'s.
std::set<std::uint32_t> changed_files(Service& service, const Symbol& symbol) {
    const indexer::IndexSnapshot& snap = *symbol.snap;
    std::set<std::uint32_t> out;
    for (const auto& document :
         unsaved_documents(service, symbol.folder, snap, snap.symbols().language(symbol.row))) {
        if (document.file && document.view->text().find(symbol.name) != std::string::npos) {
            out.insert(*document.file);
        }
    }
    return out;
}

void indexed_sites(Service& service, Places& places, const Symbol& symbol,
                   const std::stop_token& stop, std::vector<Site>& out) {
    const indexer::IndexSnapshot& snap = *symbol.snap;
    // An edge says that a function uses `total`, not where: `o.total` beside it is read apart.
    const auto sites = indexer::settled_sites(snap, snap.row_node(symbol.row),
                                              name_scan(service, symbol, 0, stop), false);
    auto files = changed_files(service, symbol);
    for (const auto& site : sites) {
        files.insert(site.file);
    }
    for (const auto file : led_files(service, symbol, symbol.snap, stop)) {
        files.erase(file); // unsaved_uses() asks its text
    }
    for (const auto file : files) {
        const std::string& path = snap.files()[file]->path;
        const ViewPtr open = open_view(service, *symbol.folder, path);
        // In one pass: a file may have as many of them as references.
        const auto here = std::ranges::equal_range(sites, file, {}, &indexer::ReferenceSite::file);
        if (open && open->content() != snap.files()[file]->content) {
            const auto& refs = open->facts(stop).refs;
            const auto shown = places.doc(open);
            Asked ask = asked_of(service, symbol, file, open, stop);
            for (const auto& use : live_uses(ask, symbol, here)) {
                out.push_back({shown, refs.range[use.ref].bytes, use.certain,
                               refs.context[use.ref] == RefContext::write, false, use.by_text,
                               use.overloaded});
            }
            continue;
        }
        const auto text =
            open ? std::optional(places.doc(open)) : places.file(*symbol.folder, path);
        if (!text) {
            continue;
        }
        const FileFacts& facts = snap.files()[file]->extracted->facts();
        std::vector<bool> found(here.size());
        for (std::uint32_t ref = 0; ref < facts.refs.size(); ++ref) {
            const auto begin = facts.refs.range[ref].bytes.begin;
            const auto at =
                std::ranges::lower_bound(here, begin, {}, &indexer::ReferenceSite::begin);
            if (at == here.end() || at->begin != begin ||
                found[static_cast<std::size_t>(at - here.begin())]) {
                continue;
            }
            found[static_cast<std::size_t>(at - here.begin())] = true;
            out.push_back({*text,
                           {at->begin, at->end},
                           at->certain,
                           facts.refs.context[ref] == RefContext::write,
                           false});
        }
    }
}

/// The other ones of `sites`, in `open`, which an editor has edited: where that writes what the
/// file had there. None of them writes the symbol's name, so nothing finds them by it.
void moved_sites(const DocView& open, const Places::Text& text, const indexer::RecordPtr& record,
                 std::span<const indexer::ReferenceSite> sites, const std::stop_token& stop,
                 std::vector<Site>& out) {
    const auto compared = open.compared(record, stop);
    const auto site_at = [&](std::uint32_t begin) {
        return std::ranges::find(sites, begin, &indexer::ReferenceSite::begin);
    };
    const auto& indexed = record->extracted->facts();
    std::set<std::string_view> names;
    for (std::uint32_t r = 0; r < indexed.refs.size(); ++r) {
        if (site_at(indexed.refs.range[r].bytes.begin) != sites.end()) {
            names.insert(indexed.written(r));
        }
    }
    const FileFacts& facts = open.facts(stop);
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        const auto* were = names.contains(facts.written(r)) ? compared->as(r) : nullptr;
        const auto site = were == nullptr ? sites.end() : site_at(were->front());
        if (site == sites.end()) {
            continue;
        }
        const auto& span = facts.refs.range[r].bytes;
        out.push_back({text, site->as.empty() ? span : identifier_in(open.text(), span, site->as),
                       site->certain, site->write, false});
    }
}

} // namespace

std::vector<Site> uses_by_other_names(Service& service, Places& places, const Symbol& symbol,
                                      const std::stop_token& stop) {
    std::vector<Site> out;
    if (!symbol.snap || symbol.row == kNoRow) {
        return out;
    }
    const auto node = symbol.snap->row_node(symbol.row);
    for (const auto& sites : {indexer::construction_sites(*symbol.snap, node),
                              indexer::alias_sites(*symbol.snap, node)}) {
        unmoved_sites(places, symbol, sites, out);
        for (auto first = sites.begin(); first != sites.end();) {
            const auto last = std::find_if(
                first, sites.end(), [&](const auto& each) { return each.file != first->file; });
            const auto& record = symbol.snap->files()[first->file];
            const ViewPtr open = open_view(service, *symbol.folder, record->path);
            if (open && open->language() != nullptr && open->content() != record->content) {
                moved_sites(*open, places.doc(open), record, {first, last}, stop, out);
            }
            first = last;
        }
    }
    return out;
}

indexer::NameScan name_scan(Service& service, const Symbol& symbol, std::size_t limit,
                            const std::stop_token& stop) {
    return {.root = symbol.folder->root,
            .limit = limit,
            .threads = core::default_thread_count(),
            .expired = [stop] { return stop.stop_requested(); },
            .stop = stop,
            .buffer = [&service, &symbol](std::string_view path) -> std::optional<std::string> {
                const ViewPtr open = open_view(service, *symbol.folder, path);
                return open ? std::optional(std::string(open->text())) : std::nullopt;
            },
            .buffer_facts = [&service, &symbol, stop](
                                std::string_view path,
                                const core::Hash128& content) -> std::shared_ptr<const FileFacts> {
                const ViewPtr open = open_view(service, *symbol.folder, path);
                if (!open || open->content() != content || open->facts(stop).unparsed) {
                    return nullptr;
                }
                return {open, &open->facts(stop)}; // it lives as long as the document
            }};
}

void unique_sites(std::vector<Site>& sites) {
    // One place may be found as a declaration and as a use, or for two symbols:
    // the declaration stays, and a site only one of them proves is unproven.
    std::ranges::stable_sort(sites, {}, [](const Site& s) {
        return std::tuple(std::string_view(s.text.uri), s.span.begin, !s.declaration, s.certain);
    });
    const auto repeats = std::ranges::unique(sites, {}, [](const Site& s) {
        return std::tuple(std::string_view(s.text.uri), s.span.begin);
    });
    sites.erase(repeats.begin(), repeats.end());
    std::ranges::stable_sort(sites, {}, [](const Site& s) { return !s.declaration; });
}

bool within(const FileFacts& facts, std::uint32_t def, std::uint32_t scope) {
    if (scope == kNone) {
        return true;
    }
    for (std::uint32_t e = def; e != kNone; e = facts.defs.parent[e]) {
        if (e == scope) {
            return true;
        }
    }
    return false;
}

std::optional<Local> own_local(Service& service, const Symbol& symbol,
                               const std::stop_token& stop) {
    if (symbol.local) {
        return symbol.local;
    }
    if (symbol.view && symbol.param != kNone) { // that a label of a call names
        const FileFacts& facts = symbol.view->facts(stop);
        return local_at(symbol.view, facts, facts.params.span[symbol.param].begin, stop);
    }
    ViewPtr view = symbol.view;
    std::uint32_t def = symbol.def;
    if (!view && symbol.snap && symbol.row != kNoRow) {
        const auto file = symbol.snap->row_file(symbol.row);
        const auto& record = symbol.snap->files()[file];
        def = symbol.snap->row_def(symbol.row);
        view = source_view(service, {symbol.folder, record->path, symbol.snap, file}, record->path);
        if (view && view->content() != record->content) {
            return std::nullopt;
        }
    }
    if (!view || view->language() == nullptr || def == kNone) {
        return std::nullopt;
    }
    const FileFacts& facts = view->facts(stop);
    const auto name = facts.defs.name_range.at(def).bytes;
    auto local = local_at(view, facts, name.begin, stop);
    return local && local->declaration() == name ? local : std::nullopt;
}

/// What the index has of `symbol`, a definition that its document alone calls so: the one that had
/// another name when the file was indexed.
static std::optional<Symbol> before_its_rename(Service& service, const Symbol& symbol,
                                               const std::stop_token& stop) {
    const Context ctx = symbol.view ? context_of(service, *symbol.view, stop) : Context{};
    if (symbol.def == kNone || !ctx.snap || !ctx.file ||
        ctx.snap->files()[*ctx.file]->is_config()) {
        return std::nullopt;
    }
    const auto renamed = symbol.view->renamed(ctx.snap->files()[*ctx.file], stop);
    const auto was = renamed->called_before.find(symbol.def);
    if (was == renamed->called_before.end()) {
        return std::nullopt;
    }
    return symbol_for_row(service, ctx.folder, ctx.snap,
                          ctx.snap->rows_of_file(*ctx.file)[was->second], true, stop);
}

std::vector<Site> references(Service& service, Places& places, const Symbol& symbol,
                             bool include_declaration, const std::stop_token& stop) {
    std::vector<Site> out;
    if (include_declaration || symbol.requires_exact_text) {
        const auto defined = place(places, symbol, stop);
        if (!defined && symbol.requires_exact_text) {
            return out;
        }
        if (defined && include_declaration) {
            out.push_back({defined->text, defined->name, true, false, true});
        }
        if (include_declaration) {
            for (const Symbol& twin : twins(service, symbol, stop)) {
                if (const auto at = place(places, twin, stop)) {
                    out.push_back({at->text, at->name, true, false, true});
                }
            }
        }
    }
    const auto own = own_local(service, symbol, stop);
    std::vector<Site> under_old_name;
    if (symbol.param != kNone && symbol.snap && symbol.param_file != kNone) {
        indexed_parameter_sites(service, places, symbol, own.has_value(), stop, out);
    }
    if ((own && !own->shared) || symbol.param != kNone) {
        // no row, and nothing else means it
    } else if (symbol.snap && symbol.row != kNoRow) {
        indexed_sites(service, places, symbol, stop, out);
        std::ranges::move(unsaved_uses(service, places, symbol, stop), std::back_inserter(out));
    } else if (symbol.folder && symbol.folder->snapshot(stop)) {
        std::ranges::move(unsaved_uses(service, places, symbol, stop), std::back_inserter(out));
        if (const auto before = before_its_rename(service, symbol, stop)) {
            indexed_sites(service, places, *before, stop, under_old_name);
            std::ranges::move(uses_of_its_old_name(service, places, symbol, before->name, stop),
                              std::back_inserter(under_old_name));
        }
    } else if (symbol.view && symbol.def != kNone) {
        // Of a document that is in no folder: its same-name uses within the
        // definition's scope — lexical, so uncertain.
        const FileFacts& facts = symbol.view->facts(stop);
        const std::uint32_t scope = facts.defs.parent[symbol.def];
        const Places::Text text = places.doc(symbol.view);
        for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
            if (facts.refs.keyword_owner(r) == nullptr && facts.written(r) == symbol.name &&
                within(facts, facts.refs.enclosing[r], scope)) {
                out.push_back({text, facts.refs.range[r].bytes, false,
                               facts.refs.context[r] == RefContext::write, false});
            }
        }
    }
    for (Site& site : out) {
        site.span = identifier_in(site.text.locator->text(), site.span, symbol.name);
    }
    if (own) {
        if (own->shared) {
            leave_to_scopes(*own, own->view->facts(stop), out);
        }
        local_sites(places, *own, own->view->facts(stop), out);
    }
    std::ranges::move(under_old_name, std::back_inserter(out));
    unique_sites(out);
    return out;
}

} // namespace ulsp::lsp::detail
