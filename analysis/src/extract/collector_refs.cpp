// The reference rows of a file: one per name and owner, in document order, the
// most specific context of each.
#include "collector.hpp"
#include "collector_nodes.hpp"
#include "def_attributes.hpp"
#include "engine/core/error.hpp"
#include "interner.hpp"
#include "java_switch.hpp"
#include "keyword_owner.hpp"
#include "lexical_hints.hpp"
#include "nested_spans.hpp"

#include <algorithm>
#include <cctype>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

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

/// Where `text` starts in `source`, or `otherwise` when it is not a piece of it
/// (`?`, empty).
std::uint32_t spelled_at(std::string_view text, std::string_view source, std::uint32_t otherwise) {
    const auto* begin = source.data();
    const auto* end = begin + source.size();
    if (text.empty() || std::less<>{}(text.data(), begin) ||
        !std::less_equal<>{}(text.data() + text.size(), end)) {
        return otherwise;
    }
    return static_cast<std::uint32_t>(text.data() - begin);
}

/// The receiver a pattern names with `@qualifier` where no `.` spells one: the
/// type of `new Item { Id = 1 }`, the class of `\Shop\Store::$count`. A name
/// is identifier bytes, any non-ASCII one included (`Café`: C# and PHP names
/// are Unicode), joined by `.` or PHP's `\`; anything else (`new() { Id = 1 }`,
/// `$class::$count`) is an expression's.
Receiver stated_receiver(TSNode qualifier, std::string_view source) {
    const auto text = parse::node_text(qualifier, source);
    const bool name = !text.empty() && std::ranges::all_of(text, [](char c) {
        const auto byte = static_cast<unsigned char>(c);
        return c == '.' || c == '\\' || c == '_' || byte >= 0x80 || std::isalnum(byte) != 0;
    });
    if (!name) {
        return {.text = "?"};
    }
    return {.text = text, .path = text.find_first_of(".\\") != std::string_view::npos};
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

// `var a = f(), b = g()` (Swift): one node, a row of one kind per name. What
// follows a name, up to the next, is that name's; what precedes every name (a
// type, an attribute), each name's.
Collector::NameRuns Collector::name_runs(const Rows& rows) const {
    NameRuns out(scratch_);
    out.run.assign(rows.kept.size(), kNone);
    const auto alike = [&](const RawDef& d, const RawDef& head) {
        return !ts_node_is_null(d.node) && !ts_node_is_null(d.name) &&
               ts_node_eq(d.node, head.node) && d.kind == head.kind;
    };
    for (std::size_t i = 0; i < rows.kept.size();) {
        const auto& head = *rows.kept[i];
        auto j = i + 1;
        while (j < rows.kept.size() && alike(head, head) && alike(*rows.kept[j], head)) {
            ++j;
        }
        if (j - i > 1) {
            NameRuns::Run r{.names_begin = static_cast<std::uint32_t>(out.names.size()),
                            .last = static_cast<std::uint32_t>(j - 1),
                            .first = rows.emitted[i]};
            for (auto k = i; k < j; ++k) {
                out.run[k] = static_cast<std::uint32_t>(out.runs.size());
                out.names.emplace_back(ts_node_start_byte(rows.kept[k]->name),
                                       static_cast<std::uint32_t>(k));
                r.count += rows.emitted_count[k];
            }
            r.names_end = static_cast<std::uint32_t>(out.names.size());
            if (rows.emitted[j - 1] + rows.emitted_count[j - 1] - r.first != r.count) {
                throw core::InvariantError("extract::Collector::name_runs",
                                           "the rows of one declaration's " +
                                               std::to_string(r.count) + " names are not one run",
                                           "emit the rows of one node's names one after another");
            }
            std::sort(out.names.begin() + r.names_begin, out.names.end());
            out.runs.push_back(r);
        }
        i = j;
    }
    return out;
}

Collector::Owning Collector::name_owning(const Rows& rows, const NameRuns& runs,
                                         std::uint32_t around, std::uint32_t at) {
    const auto in = runs.run[around];
    if (in == kNone) {
        return {.row = around, .first = rows.emitted[around], .count = rows.emitted_count[around]};
    }
    const auto& r = runs.runs[in];
    const auto begin = runs.names.begin() + r.names_begin;
    const auto end = runs.names.begin() + r.names_end;
    const auto after = std::upper_bound(
        begin, end, at, [](std::uint32_t a, const auto& name) { return a < name.first; });
    if (after == begin) {
        return {.row = r.last, .first = r.first, .count = r.count};
    }
    const auto owner = std::prev(after)->second;
    return {.row = owner, .first = rows.emitted[owner], .count = rows.emitted_count[owner]};
}

void Collector::add_refs(FileFacts& f, Interner& intern, const ReceiverRules& receivers,
                         Rows& rows) {
    // Document order, then the most specific context of a name first. The
    // order is computed once per reference: comparing through the nodes costs
    // six calls into the tree per comparison, and the sort was most of finalize.
    struct Slot {
        std::uint64_t span; // span_key: start, then end
        std::uint32_t rank; // also, context (most specific first), unowned, guarded, unnamed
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
                         (std::uint32_t{r.also} << 16U) | (less_specific << 3U) |
                             (std::uint32_t{ts_node_is_null(r.owner)} << 2U) |
                             (std::uint32_t{r.guarded} << 1U) | std::uint32_t{r.unnamed},
                         i});
    }
    std::ranges::sort(order, [](const Slot& a, const Slot& b) {
        return std::tie(a.span, a.rank, a.index) < std::tie(b.span, b.rank, b.index);
    });
    const bool python = f.language == "python";
    const bool java = f.language == "java";
    JavaSwitches switches(source_);
    std::pmr::vector<std::uint32_t> stack(scratch_);
    const MemberSyntax syntax{.arrow = receivers.arrow,
                              .colon = receivers.colon,
                              .type_call = receivers.type_call,
                              .backslash = f.language == "php",
                              .global = f.language == "cpp"};
    std::ranges::sort(skips_, {}, &Span::begin);
    auto skip = skips_.begin();
    std::uint32_t next_def = 0;
    const auto runs = name_runs(rows);
    std::pair previous{~std::uint64_t{0}, false};
    std::pmr::unordered_map<std::uint64_t, std::uint32_t> call_refs(scratch_);
    NestedSpans other_self(other_self_); // asked in the order the references are walked
    for (const auto& slot : order) {
        const RawRef& r = refs_[slot.index];
        const auto key = slot.span;
        // A write of a local stays until the bindings are read (drop_local_writes).
        const bool local = hidden_.contains(key);
        const bool local_write = local && r.context == RefContext::write;
        if (std::pair{key, r.also} == previous || rows.by_name_span.contains(key) ||
            (local && !local_write)) {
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
        const auto selector =
            java && r.context == RefContext::read ? switches.receiver(r.name) : std::nullopt;
        if (selector && selector->text == JavaSwitches::kLocal) {
            continue;
        }
        const bool stated = r.context != RefContext::inherit && !ts_node_is_null(r.owner);
        const auto receiver =
            selector ? *selector
            : stated ? stated_receiver(r.owner, source_)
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
        const auto owning = stack.empty() ? Owning{} : name_owning(rows, runs, stack.back(), at);
        const auto around = owning.row;
        const auto name = intern(parse::node_text(r.name, source_));
        const auto range = range_of(r.name);
        // `T::new()` in `fn f<T>()`: a receiver that names nothing.
        const bool unnamed_receiver = type_parameter(receiver.text, r.name);
        const auto receiver_name =
            unnamed_receiver ? intern("?" + std::string(receiver.text)) : intern(receiver.text);
        // Where it is spelled, kept: found again by a search, a long line of
        // calls is read once per call (libc++'s rfind scans from the start).
        const auto receiver_at = unnamed_receiver ? at : spelled_at(receiver.text, source_, at);
        // A guarded base (`include M` in an arm of a class body) is the class's
        // around it; one in a method, or in a block whose `self` is another
        // (`Class.new { include M if x }`, `x.instance_eval { ... }`), is no class's.
        const bool in_method =
            r.guarded && !stack.empty() && !owns_members(rows.kept[around]->kind);
        const auto block = r.guarded && !stack.empty()
                               ? other_self.innermost(at, ts_node_end_byte(r.name))
                               : std::nullopt;
        const bool elsewhere = block && block->begin >= rows.ranges[around].bytes.begin;
        const bool owned = !stack.empty() && !r.unnamed && !r.singleton && !in_method && !elsewhere;
        // In a method, or outside any class, no singleton class is the one around;
        // nor in a block whose `self` is something else (`Class.new { extend M }`).
        const bool singleton =
            r.singleton && !stack.empty() && !elsewhere && owns_members(rows.kept[around]->kind);
        // There M is named, and that is all: no definition has it.
        const auto context =
            (r.unnamed || r.singleton) && elsewhere ? RefContext::constant : r.context;
        auto owner = owned ? owning.first : kNone;
        if (owner == kNone && r.context == RefContext::inherit && !ts_node_is_null(r.owner)) {
            owner = extended_type(f, r.owner, r.owner_more);
        }
        const auto count = owned ? owning.count : 1U;
        for (std::uint32_t i = 0; i < count; ++i) {
            f.refs.context.push_back(context);
            f.refs.name.push_back(name);
            rows.ref_nodes.push_back(r.name);
            rows.receivers_at.push_back(receiver_at);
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
            // A singleton one (`extend M if x`) keeps it: the class around may not have it.
            f.refs.guarded.push_back(r.guarded && (owned || singleton) ? 1 : 0);
            f.refs.singleton.push_back(singleton ? 1 : 0);
            if (local_write) {
                rows.local_writes.push_back(static_cast<std::uint32_t>(f.refs.size() - 1));
            }
        }
    }
}

void Collector::drop_local_writes(FileFacts& f, const Rows& rows) {
    if (rows.local_writes.empty()) {
        return;
    }
    auto& refs = f.refs;
    // Where each row lands; a dropped one lands nowhere.
    std::vector<std::uint32_t> moved(refs.size(), kNone);
    std::uint32_t out = 0;
    auto drop = rows.local_writes.begin();
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (drop != rows.local_writes.end() && *drop == r) {
            ++drop;
            continue;
        }
        moved[r] = out++;
    }
    const auto keep = [&](auto& column) {
        for (std::uint32_t r = 0; r < moved.size(); ++r) {
            if (moved[r] != kNone) {
                column[moved[r]] = column[r];
            }
        }
        column.resize(out);
    };
    keep(refs.context);
    keep(refs.name);
    keep(refs.range);
    keep(refs.enclosing);
    keep(refs.receiver);
    keep(refs.receiver_is_path);
    keep(refs.receiver_type);
    keep(refs.receiver_via);
    keep(refs.guarded);
    keep(refs.singleton);
    // A keyword label is a read and its call a call: neither is dropped, both move.
    for (auto& label : refs.keyword_labels) {
        label = moved[label];
    }
    for (auto& call : refs.keyword_calls) {
        if (call != kNone) {
            call = moved[call];
        }
    }
}

} // namespace ulsp::analysis::extract::detail
