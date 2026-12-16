// The reference rows of a file: one per name and owner, in document order, the
// most specific context of each.
#include "collector.hpp"
#include "collector_nodes.hpp"
#include "def_attributes.hpp"
#include "interner.hpp"
#include "keyword_owner.hpp"
#include "lexical_hints.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

bool may_hold_comment(std::string_view line) {
    return line.find_first_of("#;%") != std::string_view::npos ||
           line.find("//") != std::string_view::npos || line.find("--") != std::string_view::npos;
}

// Where `name` starts, or where the line comments just before it do: one that
// ends `the store.` is no member access.
std::uint32_t before_comments(TSNode name, std::string_view source) {
    auto at = ts_node_start_byte(name);
    for (;;) {
        const auto last = source.substr(0, at).find_last_not_of(" \t\r\n");
        if (last == std::string_view::npos ||
            std::string_view(".:>").find(source[last]) == std::string_view::npos ||
            source.substr(last, at - last).find('\n') == std::string_view::npos) {
            return at;
        }
        // Python's `if x:` ends like that too: the tree is asked about a line
        // only when a comment may be in it.
        const auto line = source.substr(0, last);
        if (!may_hold_comment(line.substr(line.rfind('\n') + 1))) {
            return at;
        }
        const auto end = static_cast<std::uint32_t>(last);
        const auto node = ts_node_descendant_for_byte_range(ts_tree_root_node(name.tree), end, end);
        if (!ts_node_is_extra(node) || ts_node_start_byte(node) >= at) {
            return at;
        }
        at = ts_node_start_byte(node);
    }
}

} // namespace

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

namespace {

/// `case RED:` in Java's `switch (color)` is read as `color.RED`: the enum's
/// own, whatever else is called RED. Any other selector is an expression.
std::optional<Receiver> java_case_selector(TSNode label, std::string_view source) {
    const auto type = [](TSNode n) { return std::string_view(ts_node_type(n)); };
    auto around = parse::parent_of(label);
    if (ts_node_is_null(around) || type(around) != "switch_label") {
        return std::nullopt;
    }
    while (!ts_node_is_null(around) && type(around) != "switch_expression" &&
           type(around) != "switch_statement") {
        around = parse::parent_of(around);
    }
    if (ts_node_is_null(around)) {
        return Receiver{.text = "?", .path = false};
    }
    constexpr std::string_view field = "condition";
    const auto selector = ts_node_named_child(
        ts_node_child_by_field_name(around, field.data(), static_cast<std::uint32_t>(field.size())),
        0);
    const bool named = !ts_node_is_null(selector) && type(selector) == "identifier";
    return Receiver{.text = named ? parse::node_text(selector, source) : "?", .path = false};
}

} // namespace

void Collector::add_refs(FileFacts& f, Interner& intern, const ReceiverRules& receivers,
                         Rows& rows) {
    // Document order, then the most specific context of a name first. The
    // order is computed once per reference: comparing through the nodes costs
    // six calls into the tree per comparison, and the sort was most of finalize.
    struct Slot {
        std::uint64_t span; // span_key: start, then end
        std::uint32_t rank; // also, context (most specific first), unowned, unnamed
        std::uint32_t index;
    };

    std::pmr::vector<Slot> order(scratch_);
    order.reserve(refs_.size());
    for (std::uint32_t i = 0; i < refs_.size(); ++i) {
        const RawRef& r = refs_[i];
        // ref_context_rank is a small non-negative number: eight bits hold it.
        const auto less_specific =
            static_cast<std::uint32_t>(0xFF - ref_context_rank(r.context)) & 0xFFU;
        order.push_back({span_key(r.name),
                         (std::uint32_t{r.also} << 16U) | (less_specific << 2U) |
                             (std::uint32_t{ts_node_is_null(r.owner)} << 1U) |
                             std::uint32_t{r.unnamed},
                         i});
    }
    std::ranges::sort(order, [](const Slot& a, const Slot& b) {
        return std::tie(a.span, a.rank, a.index) < std::tie(b.span, b.rank, b.index);
    });
    const bool python = f.language == "python";
    const bool java = f.language == "java";
    std::pmr::vector<std::uint32_t> stack(scratch_);
    const MemberSyntax syntax{.arrow = receivers.arrow,
                              .colon = receivers.colon,
                              .type_call = receivers.type_call,
                              .backslash = f.language == "php",
                              .global = f.language == "cpp"};
    std::ranges::sort(skips_, {}, &Span::begin);
    auto skip = skips_.begin();
    std::uint32_t next_def = 0;
    std::pair previous{~std::uint64_t{0}, false};
    std::pmr::unordered_map<std::uint64_t, std::uint32_t> call_refs(scratch_);
    for (const auto& slot : order) {
        const RawRef& r = refs_[slot.index];
        const auto key = slot.span;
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
        const auto selector = java && r.context == RefContext::read
                                  ? java_case_selector(r.name, source_)
                                  : std::nullopt;
        const auto receiver =
            selector ? *selector
                     : receiver_before(source_, before_comments(r.name, source_), syntax);
        if (r.context == RefContext::type && receiver.text.empty() &&
            type_parameter(parse::node_text(r.name, source_), r.name)) {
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
        // `T::new()` in `fn f<T>()`: a receiver that names nothing.
        const auto receiver_name = type_parameter(receiver.text, r.name)
                                       ? intern("?" + std::string(receiver.text))
                                       : intern(receiver.text);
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
