#include "engine/core/hash.hpp"
#include "engine/index/reference_sites.hpp"
#include "lsp/navigation.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <tuple>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::RefContext;
using analysis::extract::Span;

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

/// A parameter's uses in its open document, read from the current buffer's
/// lexical scopes: false when `symbol` is no parameter of an open document.
bool live_parameter_sites(Places& places, const Symbol& symbol, const std::stop_token& stop,
                          std::vector<Site>& out) {
    if (!symbol.view || symbol.param == kNone) {
        return false;
    }
    const auto& facts = symbol.view->facts(stop);
    if (symbol.param >= facts.params.size()) {
        return false;
    }
    const auto binding = facts.params.span[symbol.param];
    const auto function = facts.defs.range[facts.params.owner[symbol.param]].bytes;
    const auto text = places.doc(symbol.view);
    for (std::uint32_t ref = 0; ref < facts.refs.size(); ++ref) {
        const auto range = facts.refs.range[ref].bytes;
        if (range.begin < function.begin || range.end > function.end ||
            facts.refs.keyword_owner(ref) != nullptr ||
            facts.str(facts.refs.name[ref]) != symbol.name) {
            continue;
        }
        const auto span = identifier_in(symbol.view->text(), range, symbol.name);
        const Cursor cursor{Cursor::Kind::reference,  ref, symbol.name, span.begin, span.end,
                            facts.refs.enclosing[ref]};
        if (python_local_definition(*symbol.view, facts, cursor, stop) == binding) {
            out.push_back({text, span, true, facts.refs.context[ref] == RefContext::write, false});
        }
    }
    return true;
}

/// A parameter's uses from the index: the keyword labels bound to it and,
/// unless the open buffer answered them (`live`), the body's reads. A site
/// counts only where its file's text is still the indexed one.
void indexed_parameter_sites(Places& places, const Symbol& symbol, bool live,
                             std::vector<Site>& out) {
    const indexer::IndexSnapshot& snap = *symbol.snap;
    // Sites come grouped by file: read and compare each file's text once.
    std::optional<std::uint32_t> checked;
    std::optional<Places::Text> current;
    for (const auto& site : indexer::parameter_sites(snap, {symbol.param_file, symbol.param})) {
        if (live && !site.keyword) {
            continue;
        }
        if (checked != site.file) {
            checked = site.file;
            const auto& indexed = snap.files()[site.file];
            current = places.file(*symbol.folder, indexed->path);
            if (current && core::hash128(current->locator->text()) != indexed->content) {
                current.reset(); // changed buffers cannot recover call bindings from a stale graph
            }
        }
        if (current) {
            out.push_back({*current, {site.begin, site.end}, true, site.write, false});
        }
    }
}

void indexed_sites(Service& service, Places& places, const Symbol& symbol,
                   const std::stop_token& stop, std::vector<Site>& out) {
    const indexer::IndexSnapshot& snap = *symbol.snap;
    const auto sites = indexer::reference_sites(snap, snap.row_node(symbol.row));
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
        for (const auto& site : sites) {
            if (site.file != file) {
                continue;
            }
            const auto ref = std::find_if(
                facts.refs.range.begin(), facts.refs.range.end(),
                [&](const analysis::extract::Range& r) { return r.bytes.begin == site.begin; });
            const bool write =
                ref != facts.refs.range.end() &&
                facts.refs.context[static_cast<std::size_t>(ref - facts.refs.range.begin())] ==
                    RefContext::write;
            out.push_back({*text, {site.begin, site.end}, site.certain, write, false});
        }
    }
}

} // namespace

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
    if (symbol.param != kNone) {
        const bool live = live_parameter_sites(places, symbol, stop, out);
        if (symbol.snap && symbol.param_file != kNone) {
            indexed_parameter_sites(places, symbol, live, out);
        }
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
    std::stable_sort(out.begin(), out.end(), [](const Site& a, const Site& b) {
        return std::tuple(!a.declaration, a.text.uri, a.span.begin) <
               std::tuple(!b.declaration, b.text.uri, b.span.begin);
    });
    out.erase(std::unique(out.begin(), out.end(),
                          [](const Site& a, const Site& b) {
                              return a.text.uri == b.text.uri && a.span.begin == b.span.begin;
                          }),
              out.end());
    return out;
}

} // namespace ulsp::lsp::detail
