#include "engine/index/callers.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/file_refs.hpp"
#include "lsp/ends.hpp"
#include "lsp/unsaved.hpp"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::RefContext;
using analysis::extract::Span;

/// What a call of a node runs, and the names it is written by: its own, and for a constructor
/// those of the types it makes.
struct Called {
    std::vector<std::uint32_t> nodes;
    std::map<std::string_view, std::uint32_t> names; // each with a node that has it
};

Called called(const indexer::IndexSnapshot& snap, std::uint32_t node, indexer::FileRefs& read) {
    Called out;
    auto all = indexer::types_made_by(snap, node, read.constructors());
    all.push_back(node);
    for (const auto each : all) {
        if (const auto row = snap.graph().ref(each).row; row != indexer::kNoIndex) {
            out.names.emplace(snap.symbols().name(row), each);
            const auto twins = snap.graph().entity(each);
            out.nodes.insert(out.nodes.end(), twins.begin(), twins.end());
        }
    }
    return out;
}

/// Where indexed code calls what `used` is, by the names of it.
struct Written {
    std::vector<std::pair<indexer::ReferenceSite, std::string_view>> sites;
    bool reads = false; // none of them is a call by how it stands there
};

/// Where `source`, a definition or the top level of a file, does by what was indexed: where that
/// is proven, or for want of any such place where it may be.
Written written(const indexer::IndexSnapshot& snap, std::uint32_t source, const Called& used,
                indexer::EdgeProof edge, indexer::FileRefs& read) {
    Written out;
    for (const auto& [name, node] : used.names) {
        auto sites = indexer::sites_between(snap, source, used.nodes, name, edge, {}, &read);
        std::erase_if(sites, [](const auto& s) { return s.import; }); // which calls nothing
        // Beside a call by its name what only reads that is none. Without one something else says
        // it is: Kotlin's `till.level` calls Java's `getLevel()`.
        const bool calls =
            std::ranges::any_of(sites, std::logical_not{}, &indexer::ReferenceSite::reads);
        if (calls) {
            std::erase_if(sites, [](const auto& s) { return s.reads; });
        }
        if (std::ranges::any_of(sites, &indexer::ReferenceSite::certain)) {
            std::erase_if(sites, [](const auto& s) { return !s.certain; });
        }
        for (const auto& site : sites) {
            out.reads = out.reads || site.reads;
            out.sites.emplace_back(site, name);
        }
    }
    return out;
}

/// What `written` says in `text`, that of the file as it was indexed; nothing where it is gone.
std::vector<Span> spans(const Written& written, const std::optional<Places::Text>& text) {
    std::vector<Span> out;
    if (!text) {
        return out;
    }
    out.reserve(written.sites.size());
    for (const auto& [site, name] : written.sites) {
        out.push_back(identifier_in(text->locator->text(), {site.begin, site.end}, name));
    }
    return out;
}

/// The words by which `source` uses `target` and that are no name of it: `start` of
/// `import { open as start }`, `Till` for its constructor.
std::set<std::string> otherwise(const indexer::IndexSnapshot& snap, std::uint32_t source,
                                std::uint32_t target, indexer::FileRefs& read) {
    std::set<std::string> out;
    for (const auto& sites : {indexer::construction_sites(snap, target, &read),
                              indexer::alias_sites(snap, target, &read)}) {
        for (const auto& site : sites) {
            if (site.source == source) {
                out.insert(site.as);
            }
        }
    }
    return out;
}

/// Whether definition `def` of `facts` writes one of `words`, or `words` is empty.
bool writes(const FileFacts& facts, std::uint32_t def, const std::set<std::string>& words) {
    for (std::uint32_t r = 0; r < facts.refs.size() && !words.empty(); ++r) {
        if (facts.refs.enclosing[r] == def && facts.refs.context[r] != RefContext::import &&
            words.contains(std::string(facts.written(r)))) {
            return true;
        }
    }
    return words.empty();
}

/// The definition of an indexed file that is `node`, or what the file runs outside of any.
Symbol end_of(Service& service, const Symbol& of, std::uint32_t node, bool certain,
              const std::stop_token& stop) {
    const auto& ref = of.snap->graph().ref(node);
    if (ref.row != indexer::kNoIndex) {
        return symbol_for_row(service, of.folder, of.snap, ref.row, certain, stop);
    }
    return {.folder = of.folder,
            .snap = of.snap,
            .view = {},
            .certain = certain,
            .name = {},
            .module = ref.file};
}

/// Who calls in one buffer: by the definition around it, where.
class LiveCallers {
public:
    explicit LiveCallers(Service& service) : service_(service) {}

    /// Those that call `target`, one of what is asked about, which the index has `sites` of in
    /// `ask`'s document. The definition `itself` is no caller.
    void look(Asked& ask, const Symbol& target, std::span<const indexer::ReferenceSite> sites,
              std::optional<std::uint32_t> itself) {
        const FileFacts& facts = ask.facts;
        const auto means_it = [&](std::uint32_t ref) {
            return std::ranges::any_of(
                meant(ask, ref), [&](const Symbol& each) { return same_definition(each, target); });
        };
        for (const auto name : names_in(facts, target.name)) {
            if (ask.ctx.file && target.row != kNoRow && name == target.name) {
                for (const auto& use :
                     live_uses(service_, target, *ask.ctx.file, *ask.view, sites, ask.stop)) {
                    if (!use.open || means_it(use.ref)) {
                        add(ask, use.ref, itself);
                    }
                }
                continue;
            }
            for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
                if (facts.written(r) == name && facts.refs.keyword_owner(r) == nullptr &&
                    facts.refs.context[r] != RefContext::import && means_it(r)) {
                    add(ask, r, itself);
                }
            }
        }
    }

    /// What was found in `ask`'s document since the last time. `reads(def)`: whether what only
    /// reads the name there calls it.
    template <class Reads>
    void take(Asked& ask, Places& places, const Reads& reads, std::vector<Call>& out) {
        for (auto& [def, at] : found_) {
            auto& those = at.calls.empty() && reads(def) ? at.reads : at.calls;
            if (those.empty()) {
                continue;
            }
            Symbol end =
                def == kNone
                    ? Symbol{.folder = ask.ctx.folder,
                             .snap = ask.ctx.snap,
                             .view = ask.view,
                             .name = {},
                             .module = ask.ctx.file.value_or(kNone)}
                    : ask.symbol(def, true, std::string(ask.facts.str(ask.facts.defs.name[def])));
            std::vector<Span> spans;
            spans.reserve(those.size());
            for (const auto& [begin, end_at] : those) {
                spans.push_back({begin, end_at});
            }
            out.push_back({std::move(end), places.doc(ask.view), std::move(spans)});
        }
        found_.clear();
    }

private:
    struct At {
        std::map<std::uint32_t, std::uint32_t> calls; // by where each begins, its end
        std::map<std::uint32_t, std::uint32_t> reads;
    };

    void add(const Asked& ask, std::uint32_t ref, std::optional<std::uint32_t> itself) {
        const auto& refs = ask.facts.refs;
        if (refs.context[ref] == RefContext::import || refs.enclosing[ref] == itself) {
            return;
        }
        const auto cursor = ask.cursor(ref);
        At& at = found_[refs.enclosing[ref]];
        (indexer::only_reads(ask.facts, ref) ? at.reads : at.calls)
            .emplace(cursor.begin, cursor.end);
    }

    Service& service_;
    std::map<std::uint32_t, At> found_; // kNone: outside of any definition
};

/// What the buffer of `ask` calls in definition `def`, kNone: outside of any.
std::vector<Call> live_callees(Asked& ask, Places& places, std::uint32_t def) {
    const FileFacts& facts = ask.facts;
    std::vector<Call> out;
    std::map<EndKey, std::size_t> known; // into out
    const auto add = [&](Symbol end, std::optional<Span> at) {
        const auto [its, fresh] = known.try_emplace(key_of(end), out.size());
        if (fresh) {
            out.push_back({std::move(end), places.doc(ask.view), {}});
        }
        if (at) {
            out[its->second].at.push_back(*at);
        }
    };
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        const auto kind = analysis::graph::edge_kind(facts.refs.context[r]);
        if (facts.refs.enclosing[r] != def || !kind || !analysis::graph::is_call(*kind) ||
            facts.refs.keyword_owner(r) != nullptr) {
            continue;
        }
        const auto cursor = ask.cursor(r);
        for (Symbol& each : meant(ask, r)) {
            if (each.def == kNone && each.row == kNoRow) {
                continue; // a parameter, a module
            }
            if (each.row == kNoRow && each.view == ask.view) {
                if (each.local && !may_be_called(each)) {
                    continue;
                }
                each = ask.symbol(each.def, each.certain, each.name);
            }
            add(std::move(each), Span{cursor.begin, cursor.end});
        }
    }
    // The edges of calls that write no name of what they call.
    const Row row = def == kNone ? kNoRow : ask.row(def);
    if (ask.record == nullptr || !ask.ctx.file || (def != kNone && row == kNoRow)) {
        return out;
    }
    const auto& snap = *ask.ctx.snap;
    const auto source = row == kNoRow ? snap.file_node(*ask.ctx.file) : snap.row_node(row);
    const Symbol own{.folder = ask.ctx.folder, .snap = ask.ctx.snap, .view = {}, .name = {}};
    for (const indexer::QueryEdge& e : snap.graph().entity_out(source)) {
        if (!analysis::graph::is_call(e.kind) || snap.graph().ref(e.node).row == kNoRow) {
            continue;
        }
        const auto proof = indexer::proof_of(e);
        if (written(snap, source, called(snap, e.node, ask.read()), proof, ask.read())
                .sites.empty() &&
            writes(facts, def, otherwise(snap, source, e.node, ask.read()))) {
            add(end_of(ask.service, own, e.node, proof == indexer::EdgeProof::proven, ask.stop),
                std::nullopt);
        }
    }
    return out;
}

} // namespace

std::vector<Call> callers(Service& service, Places& places, const Symbol& symbol,
                          const std::stop_token& stop) {
    std::vector<Call> out;
    LiveCallers live(service);
    if (!symbol.snap || symbol.row == kNoRow) { // no other file has heard of it
        if (symbol.view && symbol.def != kNone) {
            Asked ask(service, symbol.view, stop);
            live.look(ask, symbol, {}, std::nullopt);
            live.take(ask, places, [](std::uint32_t) { return false; }, out);
        }
        return out;
    }
    const indexer::IndexSnapshot& snap = *symbol.snap;
    const auto node = snap.row_node(symbol.row);
    indexer::FileRefs read(snap); // the callers of a function stand together
    const Called ours = called(snap, node, read);
    const Buffers buffers = changed_buffers(service, symbol.folder, snap);
    std::map<std::uint32_t, indexer::EdgeProof> users; // by node, the surest edge
    for (const indexer::QueryEdge& e : indexer::uses_of(snap, node)) {
        if (analysis::graph::is_call(e.kind)) {
            auto& proof = users.try_emplace(e.node, indexer::EdgeProof::guess).first->second;
            proof = std::max(proof, indexer::proof_of(e));
        }
    }
    std::map<std::uint32_t, std::vector<std::uint32_t>> unwritten; // of buffers, who writes no name
    std::set<std::uint32_t> reading; // of buffers, who calls it by what only reads its name
    for (const auto& [user, proof] : users) {
        const auto file = snap.graph().ref(user).file;
        const Written its = written(snap, user, ours, proof, read);
        if (buffers.contains(file)) {
            if (its.sites.empty()) {
                unwritten[file].push_back(user);
            } else if (its.reads) {
                reading.insert(user);
            }
            continue;
        }
        const auto text = places.file(*symbol.folder, snap.files()[file]->path);
        out.push_back({end_of(service, symbol, user, proof == indexer::EdgeProof::proven, stop),
                       text, spans(its, text)});
    }
    // What may run it as well: a call of a method that it overrides.
    const auto overridden =
        buffers.empty() ? std::vector<std::uint32_t>{} : indexer::overridden_by(snap, node);
    std::map<std::uint32_t, std::vector<indexer::ReferenceSite>> sites; // by what they are of
    for (const auto& [file, view] : buffers) {
        Asked ask = asked_of(service, symbol, file, view, stop);
        const auto look = [&, there = file](std::uint32_t target,
                                            std::optional<std::uint32_t> itself) {
            const Row row = snap.graph().ref(target).row;
            if (ask.view->text().find(snap.symbols().name(row)) == std::string::npos) {
                return;
            }
            const auto [known, fresh] = sites.try_emplace(target);
            if (fresh) {
                known->second = indexer::reference_sites(snap, target, {}, &read);
            }
            live.look(
                ask, symbol_for_row(service, symbol.folder, symbol.snap, row, true, stop),
                std::ranges::equal_range(known->second, there, {}, &indexer::ReferenceSite::file),
                itself);
        };
        for (const auto& [name, target] : ours.names) {
            look(target, std::nullopt);
        }
        // `super.step()` in it is no call of itself.
        const auto own =
            view == symbol.view && symbol.def != kNone ? std::optional(symbol.def) : std::nullopt;
        for (const auto base : overridden) {
            look(base, own);
        }
        const auto before = out.size();
        live.take(
            ask, places,
            [&](std::uint32_t def) {
                const Row row = def == kNone ? kNoRow : ask.row(def);
                return row != kNoRow && reading.contains(snap.row_node(row));
            },
            out);
        std::set<EndKey> known;
        for (std::size_t i = before; i < out.size(); ++i) {
            known.insert(key_of(out[i].end));
        }
        for (const auto user : unwritten[file]) {
            Symbol end = end_of(service, symbol, user, true, stop);
            const bool there = end.module != kNone || end.def != kNone;
            if (there && !known.contains(key_of(end)) &&
                writes(ask.facts, end.def, otherwise(snap, user, node, read))) {
                out.push_back({std::move(end), places.doc(view), {}});
            }
        }
    }
    return out;
}

std::vector<Call> callees(Service& service, Places& places, const Symbol& symbol,
                          const std::stop_token& stop) {
    const auto file = symbol.row == kNoRow ? symbol.module : symbol.snap->row_file(symbol.row);
    // The document that `symbol` was found in, and no later one: `def` is of that.
    const bool there = symbol.module != kNone || symbol.def != kNone;
    if (symbol.view && there && symbol.view->language() != nullptr) {
        Asked ask = file == kNone ? Asked(service, symbol.view, stop)
                                  : asked_of(service, symbol, file, symbol.view, stop);
        if (!ask.indexed) {
            return live_callees(ask, places, symbol.def);
        }
    }
    std::vector<Call> out;
    if (file == kNone) {
        return out;
    }
    const indexer::IndexSnapshot& snap = *symbol.snap;
    const auto source =
        symbol.row == kNoRow ? snap.file_node(symbol.module) : snap.row_node(symbol.row);
    indexer::FileRefs read(snap);
    std::map<std::uint32_t, indexer::EdgeProof> used; // by node, the surest edge
    for (const indexer::QueryEdge& e : snap.graph().entity_out(source)) {
        if (analysis::graph::is_call(e.kind)) {
            auto& proof = used.try_emplace(e.node, indexer::EdgeProof::guess).first->second;
            proof = std::max(proof, indexer::proof_of(e));
        }
    }
    const auto text =
        places.file(*symbol.folder, snap.files()[snap.graph().ref(source).file]->path);
    for (const auto& [node, proof] : used) {
        const Called its = called(snap, node, read);
        if (its.names.empty()) {
            continue; // a file
        }
        out.push_back({end_of(service, symbol, node, proof == indexer::EdgeProof::proven, stop),
                       text, spans(written(snap, source, its, proof, read), text)});
    }
    return out;
}

} // namespace ulsp::lsp::detail
