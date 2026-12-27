// What the index proves of a place whoever asks: which definition stands there, or which ones a
// certain edge gives it (index/asked_name.hpp).
#include "engine/index/queries.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <set>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::RefContext;
using analysis::extract::Span;
using analysis::index::Row;

std::vector<std::uint32_t> FileNames::named_at(std::uint32_t offset) {
    if (!names_) {
        const auto& defs = facts_->defs;
        names_.emplace(defs.size(), [&](std::uint32_t d) {
            const auto name = defs.name_range[d].bytes;
            const bool text =
                std::ranges::binary_search(titles_, d) && !name_byte(text_[name.begin]);
            return text ? Span{} : name; // `it("shuts", ...)` spells it
        });
    }
    return names_->at(offset);
}

std::vector<std::uint32_t> FileNames::heads_at(std::uint32_t offset) {
    if (!heads_) {
        const auto& defs = facts_->defs;
        heads_.emplace(defs.size(), [&](std::uint32_t d) {
            return analysis::extract::callable(defs.kind[d])
                       ? Span{defs.range[d].bytes.begin, defs.name_range[d].bytes.end}
                       : Span{};
        });
    }
    return heads_->at(offset);
}

std::vector<std::uint32_t> FileNames::parameters_at(std::uint32_t offset) {
    if (!parameters_) {
        parameters_.emplace(facts_->params.size(),
                            [&](std::uint32_t p) { return facts_->params.span[p]; });
    }
    return parameters_->at(offset);
}

std::size_t FileNames::ways(const std::string& name, std::uint32_t scope, bool apart) {
    std::set<WrittenWay> found;
    const auto& refs = facts_->refs;
    const auto& in = references(name).in;
    const auto here = in.find(scope);
    for (const auto i : here == in.end() ? std::vector<std::uint32_t>{} : here->second) {
        if (refs.keyword_owner(i) == nullptr && refs.context[i] != RefContext::import) {
            found.insert(written_way(*facts_, i, apart));
        }
    }
    return found.size();
}

const std::vector<Row>& FileNames::meant(const AskedName& name, std::uint32_t scope) {
    const auto [it, fresh] = meant_.try_emplace({&name, scope});
    const auto node = fresh ? node_of(scope) : kNoIndex;
    if (node == kNoIndex) {
        return it->second;
    }
    const auto& t = snap_.symbols();
    std::vector<Row> rows;
    std::set<std::string_view> symbols;
    for (const QueryEdge& e : snap_.graph().out(node)) {
        const Row to = snap_.graph().ref(e.node).row;
        if (to == kNoIndex || !is_dependency(e.kind) || t.name(to) != name.text()) {
            continue;
        }
        if (!certain(e)) {
            return it->second;
        }
        rows.push_back(to);
        symbols.insert(t.qualified_name(to));
    }
    if (symbols.size() >= ways(std::string(name.text()), scope, name.crowded())) {
        it->second = std::move(rows);
    }
    return it->second;
}

std::optional<ProvenPlace> FileNames::proven(const AskedName& name, std::uint32_t begin) {
    const auto& defs = facts_->defs;
    if (const auto named = named_at(begin); !named.empty()) {
        const auto d = named.front();
        // `const { run } = till` may read a member (may_take_a_member).
        const bool value = defs.kind[d] == DefKind::constant || defs.kind[d] == DefKind::variable;
        const auto heads = heads_at(begin);
        if (rows_[d] == kNoIndex || facts_->str(defs.name[d]) != name.text() ||
            (value && speech(language_->id()) == speech("javascript")) ||
            std::ranges::any_of(heads, [&](std::uint32_t head) { return head != d; }) ||
            of_any_type(snap_, snap_.row_node(rows_[d])) || handed_on(d, name.text(), begin)) {
            return std::nullopt;
        }
        return ProvenPlace{{rows_[d]}, true};
    }
    const auto ref = reference(std::string(name.text()), begin);
    if (!ref || facts_->refs.keyword_owner(*ref) != nullptr ||
        facts_->refs.context[*ref] == RefContext::import || !heads_at(begin).empty() ||
        !parameters_at(begin).empty()) {
        return std::nullopt;
    }
    const auto& rows = meant(name, facts_->refs.enclosing[*ref]);
    return rows.empty() ? std::nullopt : std::optional(ProvenPlace{rows, false});
}

} // namespace ulsp::indexer
