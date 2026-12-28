#include "engine/core/hash.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/reference_sites.hpp"
#include "lsp/navigation.hpp"
#include "lsp/type_imports.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <tuple>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::RefContext;
using analysis::extract::Span;

/// The references named `name` in `facts` whose enclosing definition is in
/// `scopes` (kNone: top level), each with that scope's certainty.
void scan(const FileFacts& facts, std::string_view name,
          const std::map<std::uint32_t, bool>& scopes, const Places::Text& text,
          std::vector<Site>& out) {
    for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
        if (facts.refs.keyword_owner(i) != nullptr || facts.str(facts.refs.name[i]) != name) {
            continue;
        }
        auto scope = scopes.find(facts.refs.enclosing[i]);
        if (scope == scopes.end() && facts.refs.context[i] == RefContext::import &&
            !scopes.empty()) {
            scope = scopes.begin(); // an import names the symbol from the file's top
        }
        if (scope == scopes.end()) {
            continue;
        }
        out.push_back({text, facts.refs.range[i].bytes, scope->second,
                       facts.refs.context[i] == RefContext::write, false});
    }
}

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
    for (std::uint32_t r = 0; r < facts.refs.size() && !of_a_type(facts, own.def); ++r) {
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

/// A parameter's uses from the index: the keyword labels bound to it and,
/// unless its document answered them (`live`), the body's reads.
void indexed_parameter_sites(Places& places, const Symbol& symbol, bool live,
                             std::vector<Site>& out) {
    auto sites = indexer::parameter_sites(*symbol.snap, {symbol.param_file, symbol.param});
    if (live) {
        std::erase_if(sites, [](const auto& site) { return !site.keyword; });
    }
    unmoved_sites(places, symbol, sites, out);
}

void indexed_sites(Service& service, Places& places, const Symbol& symbol,
                   const std::stop_token& stop, std::vector<Site>& out) {
    const indexer::IndexSnapshot& snap = *symbol.snap;
    // An edge says that a function uses `total`, not where: `o.total` beside it is read apart.
    const auto sites = indexer::settled_sites(snap, snap.row_node(symbol.row),
                                              name_scan(service, symbol, 0, stop), false);
    // Per file: the sources (scopes) that reference the symbol, with certainty.
    std::map<std::uint32_t, std::map<std::uint32_t, bool>>
        by_file; // file -> source node -> certain
    for (const auto& site : sites) {
        auto [it, inserted] = by_file[site.file].try_emplace(site.source, site.certain);
        it->second = it->second && site.certain;
    }
    for (const auto& [file, sources] : by_file) {
        const std::string& path = snap.files()[file]->path;
        const ViewPtr open = open_view(service, *symbol.folder, path);
        if (open && open->language() != nullptr &&
            core::hash128(open->text()) != snap.files()[file]->content) {
            const FileFacts& live = open->facts(stop);
            std::map<std::uint32_t, bool> scopes;
            for (const auto& [source, certain] : sources) {
                const indexer::NodeRef& ref = snap.graph().ref(source);
                const std::uint32_t scope =
                    ref.row == indexer::kNoIndex ? kNone : live_def(snap, ref.row, live);
                if (ref.row == indexer::kNoIndex || scope != kNone) {
                    scopes.emplace(scope, certain);
                }
            }
            scan(live, symbol.name, scopes, places.doc(open), out);
            continue;
        }
        const auto text =
            open ? std::optional(places.doc(open)) : places.file(*symbol.folder, path);
        if (!text) {
            continue;
        }
        const FileFacts& facts = snap.files()[file]->extracted->facts();
        // In one pass: a file may have as many of them as references.
        const auto here = std::ranges::equal_range(sites, file, {}, &indexer::ReferenceSite::file);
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

} // namespace

std::vector<Site> uses_by_other_names(Places& places, const Symbol& symbol) {
    std::vector<Site> out;
    if (symbol.snap && symbol.row != kNoRow) {
        const auto node = symbol.snap->row_node(symbol.row);
        unmoved_sites(places, symbol, indexer::construction_sites(*symbol.snap, node), out);
        unmoved_sites(places, symbol, indexer::alias_sites(*symbol.snap, node), out);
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
    ViewPtr view = symbol.view;
    std::uint32_t def = symbol.def;
    if (!view && symbol.snap && symbol.row != kNoRow) {
        const auto file = symbol.snap->row_file(symbol.row);
        const auto& record = symbol.snap->files()[file];
        def = symbol.snap->row_def(symbol.row);
        view = source_view(service, {symbol.folder, record->path, symbol.snap, file}, record->path);
        if (view && core::hash128(view->text()) != record->content) {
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
    if (symbol.param != kNone && symbol.snap && symbol.param_file != kNone) {
        indexed_parameter_sites(places, symbol, symbol.local.has_value(), out);
    }
    if ((own && !own->shared) || symbol.param != kNone) {
        // no row, and nothing else means it
    } else if (symbol.snap && symbol.row != kNoRow) {
        indexed_sites(service, places, symbol, stop, out);
    } else if (symbol.view && symbol.def != kNone) {
        // Only in an open document: its same-name uses within the
        // definition's scope — lexical, so uncertain.
        const FileFacts& facts = symbol.view->facts(stop);
        const std::uint32_t scope = facts.defs.parent[symbol.def];
        const Places::Text text = places.doc(symbol.view);
        for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
            if (facts.refs.keyword_owner(r) == nullptr &&
                facts.str(facts.refs.name[r]) == symbol.name &&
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
    unique_sites(out);
    return out;
}

} // namespace ulsp::lsp::detail
