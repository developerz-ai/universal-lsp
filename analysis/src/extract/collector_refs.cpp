// The reference rows of a file: one per name and owner, in document order, the
// most specific context of each.
#include "collector.hpp"
#include "collector_nodes.hpp"
#include "def_attributes.hpp"
#include "interner.hpp"
#include "keyword_owner.hpp"
#include "lexical_hints.hpp"

#include <algorithm>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace ulsp::analysis::extract::detail {

// The type in this file an `extension Outer.Inner: Base` gives its base to.
std::uint32_t Collector::extended_type(const FileFacts& f, TSNode owner, TSNode more) const {
    std::string type(parse::node_text(owner, source_));
    if (!ts_node_is_null(more)) {
        type += ".";
        type += parse::node_text(more, source_);
    }
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        if (f.defs.kind[d] != DefKind::module && owns_members(f.defs.kind[d]) &&
            f.str(f.defs.qualified_name[d]) == type) {
            return d;
        }
    }
    return kNone;
}

void Collector::add_refs(FileFacts& f, Interner& intern, const ReceiverRules& receivers,
                         Rows& rows) {
    std::ranges::sort(refs_, [](const RawRef& a, const RawRef& b) {
        return std::make_tuple(ts_node_start_byte(a.name), ts_node_end_byte(a.name), a.also,
                               -ref_context_rank(a.context), ts_node_is_null(a.owner), a.unnamed) <
               std::make_tuple(ts_node_start_byte(b.name), ts_node_end_byte(b.name), b.also,
                               -ref_context_rank(b.context), ts_node_is_null(b.owner), b.unnamed);
    });
    const bool python = f.language == "python";
    std::pmr::vector<std::uint32_t> stack(scratch_);
    const MemberSyntax syntax{.arrow = receivers.arrow,
                              .colon = receivers.colon,
                              .type_call = receivers.type_call,
                              .backslash = f.language == "php"};
    std::ranges::sort(skips_, {}, &Span::begin);
    auto skip = skips_.begin();
    std::uint32_t next_def = 0;
    std::pair previous{~std::uint64_t{0}, false};
    std::pmr::unordered_map<std::uint64_t, std::uint32_t> call_refs(scratch_);
    for (const auto& r : refs_) {
        const auto key = span_key(r.name);
        if (std::pair{key, r.also} == previous || rows.by_name_span.contains(key) ||
            hidden_.contains(key)) {
            continue;
        }
        previous = {key, r.also};
        const auto at = ts_node_start_byte(r.name);
        while (skip != skips_.end() && skip->end <= at) {
            ++skip;
        }
        if (skip != skips_.end() && skip->begin <= at) {
            continue;
        }
        while (next_def < rows.kept.size() && ts_node_start_byte(rows.kept[next_def]->node) <= at) {
            stack.push_back(next_def++);
        }
        while (!stack.empty() && !contains(rows.ranges[stack.back()].bytes, r.name)) {
            stack.pop_back();
        }
        const auto name = intern(parse::node_text(r.name, source_));
        const auto range = range_of(r.name);
        const auto receiver = receiver_before(source_, at, syntax);
        const auto receiver_name = intern(receiver.text);
        const bool owned = !stack.empty() && !r.unnamed;
        auto owner = owned ? rows.emitted[stack.back()] : kNone;
        if (owner == kNone && r.context == RefContext::inherit && !ts_node_is_null(r.owner)) {
            owner = extended_type(f, r.owner, r.owner_more);
        }
        const auto count = owned ? rows.emitted_count[stack.back()] : 1U;
        for (std::uint32_t i = 0; i < count; ++i) {
            f.refs.context.push_back(r.context);
            f.refs.name.push_back(name);
            rows.ref_nodes.push_back(r.name);
            f.refs.range.push_back(range);
            f.refs.enclosing.push_back(owner + i);
            if (python && r.context == RefContext::call) {
                call_refs.emplace(key, static_cast<std::uint32_t>(f.refs.size() - 1));
            } else if (python && r.context == RefContext::read) {
                record_keyword_owner(f.refs, r.name, call_refs);
            }
            f.refs.receiver.push_back(receiver_name);
            f.refs.receiver_is_path.push_back(receiver.path ? 1 : 0);
            f.refs.receiver_type.emplace_back();
            f.refs.receiver_via.push_back(TypeVia::none);
        }
    }
}

} // namespace ulsp::analysis::extract::detail
