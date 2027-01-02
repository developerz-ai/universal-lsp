#include "engine/index/callers.hpp"
#include "lsp/calls_written.hpp"
#include "lsp/compared.hpp"
#include "lsp/still_calls.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::RefContext;
using analysis::extract::Span;

/// What is called by `edges`, those out of one function, each with its surest edge.
std::map<std::uint32_t, indexer::EdgeProof> calls_by(const std::vector<indexer::QueryEdge>& edges) {
    std::map<std::uint32_t, indexer::EdgeProof> out;
    for (const indexer::QueryEdge& e : edges) {
        if (analysis::graph::is_call(e.kind)) {
            auto& proof = out.try_emplace(e.node, indexer::EdgeProof::guess).first->second;
            proof = std::max(proof, indexer::proof_of(e));
        }
    }
    return out;
}

/// The edges out of `source`, which the document of `ask` has, and of what else declares it: not
/// those of a body that its document has no more.
std::vector<indexer::QueryEdge> edges_left(const Asked& ask, std::uint32_t source) {
    const auto& graph = ask.ctx.snap->graph();
    std::vector<indexer::QueryEdge> out;
    for (const auto each : graph.entity(source)) {
        const auto its =
            each == source ? std::nullopt
                           : std::optional(symbol_for_row(ask.service, ask.ctx.folder, ask.ctx.snap,
                                                          graph.ref(each).row, true, ask.stop));
        if (!its || !its->view || its->def != kNone) {
            const auto edges = graph.out(each);
            out.insert(out.end(), edges.begin(), edges.end());
        }
    }
    return out;
}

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
    const auto compared = ask.record ? ask.view->compared(ask.record, ask.stop) : nullptr;

    // What an edge alone says to be a call, by where the first that was alike began: `: Till(1)` of
    // C++, and the call of what a variable holds.
    struct Held {
        bool call = false; // it looks like one
        std::vector<Span> at;
    };

    std::map<std::uint32_t, Held> held;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (facts.refs.enclosing[r] != def || facts.refs.context[r] == RefContext::import ||
            facts.refs.keyword_owner(r) != nullptr) {
            continue;
        }
        const auto cursor = ask.cursor(r);
        const bool call = calls(facts, r);
        const auto hold = [&] {
            if (const auto* were = compared ? compared->as(r) : nullptr) {
                Held& those = held[were->front()];
                those.call = call;
                those.at.push_back({cursor.begin, cursor.end});
            }
        };
        if (!call) {
            hold();
            continue;
        }
        for (Symbol& each : meant(ask, r)) {
            const bool here = each.row == kNoRow && each.view == ask.view;
            if (here && each.local && (each.def == kNone || !may_be_called(each))) {
                hold();
                continue;
            }
            if (each.def == kNone && each.row == kNoRow) {
                continue; // a module
            }
            if (here) {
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
    for (const auto& [node, proof] : calls_by(edges_left(ask, source))) {
        if (snap.graph().ref(node).row == kNoRow) {
            continue;
        }
        const Called its = called(snap, node, ask.read());
        const auto sites = written(snap, source, its, proof, ask.read()).sites;
        const bool proven = proof == indexer::EdgeProof::proven;
        const auto end = [&, to = node] { return end_of(ask.service, own, to, proven, ask.stop); };
        if (sites.empty() && still_calls(snap, source, ask, def,
                                         otherwise(snap, source, node, ask.read()), its.nodes)) {
            add(end(), std::nullopt);
        }
        bool asked = false;
        bool named = false; // by a call of it, and what else has its name is none
        for (const auto& [site, name] : sites) {
            const auto those = held.find(site.begin);
            if (those == held.end()) {
                continue;
            }
            if (!asked) {
                asked = true;
                named = known.contains(key_of(end()));
            }
            if (those->second.call || !named) {
                for (const Span& at : those->second.at) {
                    add(end(), at);
                }
            }
        }
    }
    return out;
}

} // namespace

std::vector<Call> callees(Service& service, Places& places, const Symbol& symbol,
                          const std::stop_token& stop) {
    const auto file = symbol.row == kNoRow ? symbol.module : symbol.snap->row_file(symbol.row);
    // The document that `symbol` was found in, and no later one: `def` is of that. Not where it has
    // the definition no longer.
    const bool there = symbol.row == kNoRow || symbol.def != kNone;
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
    const auto text =
        places.file(*symbol.folder, snap.files()[snap.graph().ref(source).file]->path);
    for (const auto& [node, proof] : calls_by(snap.graph().entity_out(source))) {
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
