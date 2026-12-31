#include "index/own_blocks.hpp"

#include "analysis/extract/own_blocks.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "engine/index/callers.hpp"

#include <algorithm>
#include <vector>

namespace ulsp::indexer {

using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;

bool OwnBlocks::only(std::uint32_t node, const QueryEdge& use) {
    const NodeRef& type = snap_.graph().ref(node);
    if (use.kind != EdgeKind::references || type.row == kNoIndex) {
        return false;
    }
    if (const auto kind = snap_.symbols().kind[type.row];
        !analysis::graph::names_type(kind) && kind != NodeKind::module) { // Elixir's struct is one
        return false;
    }
    const NodeRef& from = snap_.graph().ref(use.node);
    const auto& record = *snap_.files()[from.file];
    if (!analysis::extract::has_own_blocks(record.language())) {
        return false; // before its facts are asked for
    }
    const auto scope = from.row == kNoIndex ? analysis::extract::kNone : snap_.row_def(from.row);
    if (!has_heads(from.file, scope)) {
        return false; // as nearly every function, before anybody asks what its names are of
    }
    const auto& refs = record.extracted->facts().refs;
    const auto heads = [&](std::uint32_t ref) {
        return analysis::extract::heads_own_block(refs, ref);
    };
    // By whatever name: `impl From<Low> for u8` below `use Till as Low` uses it.
    const auto all = read_.of_symbol(from.file, scope, type.row);
    return !all.empty() && std::ranges::all_of(all, heads);
}

bool OwnBlocks::has_heads(std::uint32_t file, std::uint32_t scope) {
    const auto [known, fresh] = heads_.try_emplace(file);
    if (fresh) {
        const auto& refs = snap_.files()[file]->extracted->facts().refs;
        for (std::uint32_t i = 0; i < refs.size(); ++i) {
            if (analysis::extract::heads_own_block(refs, i)) {
                known->second.insert(refs.enclosing[i]);
            }
        }
    }
    return known->second.contains(scope);
}

bool OwnBlocks::only_beside(std::uint32_t node, const QueryEdge& use) {
    const auto& g = snap_.graph();
    return g.ref(node).file == g.ref(use.node).file && only(node, use);
}

UsesWalk::UsesWalk(const IndexSnapshot& snap)
    : snap_(snap), constructors_(snap), blocks_(std::make_unique<OwnBlocks>(snap)),
      given_(snap.graph().set_count(), 0) {}

UsesWalk::~UsesWalk() = default;

std::vector<QueryEdge> UsesWalk::users_of(std::uint32_t node, std::uint64_t walks) {
    auto out = uses_of(node, walks);
    std::erase_if(out, [&](const QueryEdge& use) { return blocks_->only_beside(node, use); });
    return out;
}

} // namespace ulsp::indexer
