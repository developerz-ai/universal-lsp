#include "engine/index/callers.hpp"
#include "lsp/calls_written.hpp"
#include "lsp/other_names.hpp"
#include "lsp/still_calls.hpp"
#include "lsp/unsaved.hpp"
#include "lsp/unsaved_documents.hpp"

#include <algorithm>
#include <cstddef>
#include <span>
#include <string>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::RefContext;
using analysis::extract::Span;

/// The names by which `facts` calls something.
std::set<std::string_view> called_in(const FileFacts& facts) {
    std::set<std::string_view> out;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (calls(facts, r)) {
            out.insert(facts.written(r));
        }
    }
    return out;
}

/// Who calls in one buffer: by the definition around it, where.
class LiveCallers {
public:
    /// Those that call `target`, one of what is asked about, by one of `names`, which are
    /// names_of() it in `ask`'s document; the index has `sites` of it there. The definition
    /// `itself` is no caller.
    void look(Asked& ask, const Symbol& target, const std::set<std::string_view>& names,
              std::span<const indexer::ReferenceSite> sites, std::optional<std::uint32_t> itself) {
        const FileFacts& facts = ask.facts;
        const auto means_it = [&](std::uint32_t ref) {
            return std::ranges::any_of(
                meant(ask, ref), [&](const Symbol& each) { return same_definition(each, target); });
        };
        for (const auto name : names) {
            if (ask.ctx.file && target.row != kNoRow && name == target.name) {
                const auto uses = live_uses(ask, target, sites);
                // A definition that is proven to call it is told for that, as in written(), and not
                // for the `Other::new()` beside it.
                std::set<std::pair<std::uint32_t, bool>> proven;
                const auto stands = [&](const LiveUse& use) {
                    return std::pair(facts.refs.enclosing[use.ref], calls(facts, use.ref));
                };
                for (const auto& use : uses) {
                    if (use.certain) {
                        proven.insert(stands(use));
                    }
                }
                for (const auto& use : uses) {
                    if (use.certain ||
                        (!proven.contains(stands(use)) && (!use.open || means_it(use.ref)))) {
                        add(ask, use.ref, itself);
                    }
                }
                continue;
            }
            for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
                if (writes(facts, r, name) && facts.refs.keyword_owner(r) == nullptr &&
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
        std::map<std::uint32_t, std::uint32_t> reads; // or writes
    };

    void add(const Asked& ask, std::uint32_t ref, std::optional<std::uint32_t> itself) {
        const auto& refs = ask.facts.refs;
        if (refs.context[ref] == RefContext::import || refs.enclosing[ref] == itself) {
            return;
        }
        const auto cursor = ask.cursor(ref);
        At& at = found_[refs.enclosing[ref]];
        const bool called = calls(ask.facts, ref) || sets(ask.facts, ref);
        (called ? at.calls : at.reads).emplace(cursor.begin, cursor.end);
    }

    std::map<std::uint32_t, At> found_; // kNone: outside of any definition
};

} // namespace

/// The callers of `symbol`, a definition that no saved text has: those in the open ones.
static std::vector<Call> callers_of_typed(Service& service, Places& places, const Symbol& symbol,
                                          const std::stop_token& stop) {
    std::vector<Call> out;
    if (!symbol.view || symbol.def == kNone) {
        return out;
    }
    LiveCallers live;
    const auto look = [&](Asked ask) {
        live.look(ask, symbol, names_of(ask, symbol, called_in(ask.facts)), {}, std::nullopt);
        live.take(ask, places, [](std::uint32_t) { return false; }, out);
    };
    bool own = false;
    const auto snap = symbol.folder ? symbol.folder->snapshot(stop) : nullptr;
    for (const auto& document :
         snap ? unsaved_documents(service, symbol.folder, *snap, symbol.view->facts(stop).language)
              : std::vector<Unsaved>{}) {
        own = own || document.view == symbol.view;
        look(asked_of(service, symbol.folder, snap, document, stop));
    }
    if (!own) { // of no folder, or it was edited since
        look(Asked(service, symbol.view, stop));
    }
    return out;
}

std::vector<Call> callers(Service& service, Places& places, const Symbol& symbol,
                          const std::stop_token& stop) {
    if (!symbol.snap || symbol.row == kNoRow) {
        return callers_of_typed(service, places, symbol, stop);
    }
    std::vector<Call> out;
    LiveCallers live;
    const indexer::IndexSnapshot& snap = *symbol.snap;
    const auto node = snap.row_node(symbol.row);
    indexer::FileRefs read(snap); // the callers of a function stand together
    const Called ours = called(snap, node, read);
    const auto documents = unsaved_documents(service, symbol.folder, snap);
    std::map<std::uint32_t, indexer::EdgeProof> users; // by node, the surest edge
    for (const indexer::QueryEdge& e : indexer::uses_of(snap, node)) {
        if (analysis::graph::is_call(e.kind)) {
            auto& proof = users.try_emplace(e.node, indexer::EdgeProof::guess).first->second;
            proof = std::max(proof, indexer::proof_of(e));
        }
    }
    // Of files that a document shows with another text: who writes no name, and who calls it by
    // what only reads its name.
    std::map<std::uint32_t, std::vector<std::uint32_t>> unwritten;
    std::set<std::uint32_t> reading;
    for (const auto& [user, proof] : users) {
        const auto file = snap.graph().ref(user).file;
        const Written its = written(snap, user, ours, proof, read);
        if (shown_otherwise(documents, file)) {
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
        documents.empty() ? std::vector<std::uint32_t>{} : indexer::overridden_by(snap, node);
    std::map<std::uint32_t, std::vector<indexer::ReferenceSite>> sites; // by what they are of
    for (const auto& document : documents) {
        const ViewPtr& view = document.view;
        Asked ask = asked_of(service, symbol.folder, symbol.snap, document, stop);
        const auto called = called_in(ask.facts);
        // kNone, where the index has no such file, is after them all.
        const auto look = [&, there = document.file.value_or(kNone)](
                              std::uint32_t target, std::optional<std::uint32_t> itself) {
            const Symbol its = symbol_for_row(service, symbol.folder, symbol.snap,
                                              snap.graph().ref(target).row, true, stop);
            const auto names = names_of(ask, its, called);
            if (names.empty()) {
                return;
            }
            const auto [known, fresh] = sites.try_emplace(target);
            if (fresh) {
                known->second = indexer::reference_sites(snap, target, {}, &read);
            }
            live.look(
                ask, its, names,
                std::ranges::equal_range(known->second, there, {}, &indexer::ReferenceSite::file),
                itself);
        };
        for (const auto& [name, target] : ours.names) {
            look(target, std::nullopt);
        }
        // `super.step()` in it is no call of itself.
        std::optional<std::uint32_t> own;
        if (view == symbol.view && symbol.def != kNone) {
            own = symbol.def;
        }
        for (const auto base : overridden) {
            look(base, own);
        }
        const auto before = out.size();
        live.take(
            ask, places,
            [&](std::uint32_t def) {
                if (def == kNone) { // the file's own code, as a script has it
                    return document.file && reading.contains(snap.file_node(*document.file));
                }
                const Row row = ask.row(def);
                return row != kNoRow && reading.contains(snap.row_node(row));
            },
            out);
        std::set<EndKey> known;
        for (std::size_t i = before; i < out.size(); ++i) {
            known.insert(key_of(out[i].end));
        }
        for (const auto user :
             document.file ? unwritten[*document.file] : std::vector<std::uint32_t>{}) {
            Symbol end = end_of(service, symbol, user, true, stop);
            const bool there = end.module != kNone || end.def != kNone;
            if (there && !known.contains(key_of(end)) &&
                still_calls(snap, user, ask, end.def, otherwise(snap, user, node, read),
                            ours.nodes)) {
                out.push_back({std::move(end), places.doc(view), {}});
            }
        }
    }
    return out;
}

} // namespace ulsp::lsp::detail
