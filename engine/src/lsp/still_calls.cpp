#include "lsp/still_calls.hpp"

#include "engine/index/callers.hpp"
#include "engine/index/reference_sites.hpp"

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

/// How definition `def` of `facts` writes any of `words`.
std::set<RefContext> ways_of(const FileFacts& facts, std::uint32_t def,
                             const std::set<std::string>& words) {
    std::set<RefContext> out;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (facts.refs.enclosing[r] == def && facts.refs.context[r] != RefContext::import &&
            words.contains(std::string(facts.written(r)))) {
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

bool still_calls(const indexer::IndexSnapshot& snap, std::uint32_t source, const FileFacts& facts,
                 std::uint32_t def, const std::set<std::string>& words) {
    const auto& ref = snap.graph().ref(source);
    const FileFacts& indexed = snap.files()[ref.file]->extracted->facts();
    const auto from = ref.row == indexer::kNoIndex ? kNone : snap.row_def(ref.row);
    if (!words.empty()) {
        const auto before = ways_of(indexed, from, words);
        const bool called = std::ranges::any_of(before, [](RefContext way) { return calls(way); });
        return std::ranges::any_of(ways_of(facts, def, words), [&](RefContext way) {
            return calls(way) || (before.contains(way) && !(called && way == RefContext::read));
        });
    }
    const auto now = written_in(facts, def);
    const auto was = written_in(indexed, from);
    return std::ranges::all_of(was, [&](const auto& each) {
        const auto its = now.find(each.first);
        return its != now.end() && its->second >= each.second;
    });
}

} // namespace ulsp::lsp::detail
