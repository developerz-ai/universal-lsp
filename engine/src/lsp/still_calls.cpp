#include "lsp/still_calls.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/reference_sites.hpp"
#include "lsp/compared.hpp"
#include "lsp/ends.hpp"
#include "lsp/import_names.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <string_view>
#include <utility>

namespace ulsp::lsp::detail {

using analysis::extract::RefContext;

namespace {

bool calls(RefContext context) {
    const auto kind = analysis::graph::edge_kind(context);
    return kind && analysis::graph::is_call(*kind);
}

/// How often definition `def` of `facts` writes what, by what stands before it and its name.
std::map<std::pair<std::string_view, std::string_view>, std::size_t>
written_in(const FileFacts& facts, std::uint32_t def) {
    std::map<std::pair<std::string_view, std::string_view>, std::size_t> out;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (facts.refs.enclosing[r] == def && facts.refs.context[r] != RefContext::import) {
            ++out[{facts.str(facts.refs.receiver[r]), facts.written(r)}];
        }
    }
    return out;
}

/// Whether reference `ref` of the buffer of `ask`, by a name that an import of the indexed text
/// gave, is proven to be of a function that is none of `targets`. Of a type it says nothing: what
/// makes one may be its base's.
bool means_another(Asked& ask, std::uint32_t ref, const std::vector<std::uint32_t>& targets) {
    const FileFacts& facts = ask.facts;
    if (ask.record == nullptr ||
        !binding(ask.record->extracted->facts(), facts.written(ref)).has_value()) {
        return false; // a second name that the language has for it, as Ruby's `alias`
    }
    const auto those = meant(ask, ref);
    return !those.empty() && std::ranges::all_of(those, [&](const Symbol& each) {
        if (each.row != kNoRow) {
            return each.certain && analysis::graph::callable(each.snap->symbols().kind[each.row]) &&
                   std::ranges::find(targets, each.snap->row_node(each.row)) == targets.end();
        }
        return each.certain && each.view != nullptr && each.def != kNone &&
               analysis::extract::callable(each.view->facts(ask.stop).defs.kind[each.def]);
    });
}

/// Whether reference `ref` of the buffer of `ask` is a member of something, and the indexed text
/// has none of its name on the same there: `b.level` in place of `a.level`. What `x().level` is
/// called on it does not say, and there it is as good as it was.
bool on_another_value(const Asked& ask, std::uint32_t ref) {
    return ask.record != nullptr && ask.facts.refs.receiver[ref].length != 0 &&
           ask.view->compared(ask.record, ask.stop)->written_as(ref) == nullptr;
}

/// How definition `def` of `facts` writes any of `words`, but where `left_out(ref)`.
std::set<RefContext> ways_of(const FileFacts& facts, std::uint32_t def,
                             const std::set<std::string>& words, const auto& left_out) {
    std::set<RefContext> out;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (facts.refs.enclosing[r] == def && facts.refs.context[r] != RefContext::import &&
            words.contains(std::string(facts.written(r))) && !left_out(r)) {
            out.insert(facts.refs.context[r]);
        }
    }
    return out;
}

} // namespace

bool calls(const FileFacts& facts, std::uint32_t ref) {
    const auto context = facts.refs.context[ref];
    // C's `#ifdef DEBUG` names a macro, and does not run it.
    return calls(context) || (context == RefContext::macro && facts.language == "rust");
}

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

bool still_calls(const indexer::IndexSnapshot& snap, std::uint32_t source, Asked& ask,
                 std::uint32_t def, const std::set<std::string>& words,
                 const std::vector<std::uint32_t>& targets) {
    const auto& ref = snap.graph().ref(source);
    const FileFacts& indexed = snap.files()[ref.file]->extracted->facts();
    const auto from = ref.row == indexer::kNoIndex ? kNone : snap.row_def(ref.row);
    if (!words.empty()) {
        const auto before = ways_of(indexed, from, words, [](std::uint32_t) { return false; });
        const auto now = ways_of(ask.facts, def, words, [&](std::uint32_t each) {
            return means_another(ask, each, targets) || on_another_value(ask, each);
        });
        const bool called = std::ranges::any_of(before, [](RefContext way) { return calls(way); });
        return std::ranges::any_of(now, [&](RefContext way) {
            return calls(way) || (before.contains(way) && !(called && way == RefContext::read));
        });
    }
    const auto now = written_in(ask.facts, def);
    const auto was = written_in(indexed, from);
    return std::ranges::all_of(was, [&](const auto& each) {
        const auto its = now.find(each.first);
        return its != now.end() && its->second >= each.second;
    });
}

} // namespace ulsp::lsp::detail
