#include "ruby_examples.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "collector.hpp"

#include <algorithm>
#include <iterator>
#include <tuple>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

constexpr std::string_view kSubject = "subject";

/// An outer group before those in it.
std::tuple<std::uint32_t, std::uint32_t> document_order(Span group) {
    return {group.begin, ~group.end};
}

std::tuple<std::uint32_t, std::uint32_t> order_of(const Described& each) {
    return document_order(each.group);
}

StrRef keep(FileFacts& facts, std::string_view text) {
    if (text.empty()) {
        return {};
    }
    const StrRef ref{.offset = static_cast<std::uint32_t>(facts.strings.size()),
                     .length = static_cast<std::uint32_t>(text.size())};
    facts.strings += text;
    return ref;
}

TSNode field(TSNode node, std::string_view name) {
    return ts_node_child_by_field_name(node, name.data(), static_cast<std::uint32_t>(name.size()));
}

bool is(TSNode node, std::string_view type) {
    return !ts_node_is_null(node) && std::string_view(ts_node_type(node)) == type;
}

/// The `describe` or `context` that `call` is, by the constant it is given; a null node for any
/// other.
TSNode group_constant(TSNode call, std::string_view source) {
    const auto word =
        is(call, "call") ? parse::node_text(field(call, "method"), source) : std::string_view{};
    if (word != "describe" && word != "context") {
        return {};
    }
    const auto arguments = field(call, "arguments");
    const auto first = ts_node_is_null(arguments) ? TSNode{} : ts_node_named_child(arguments, 0);
    return is(first, "constant") || is(first, "scope_resolution") ? first : TSNode{};
}

} // namespace

DescribedClasses::DescribedClasses(const std::vector<Described>& groups)
    : groups_(groups), spans_([&] {
          std::vector<Span> spans;
          spans.reserve(groups.size());
          std::ranges::transform(groups, std::back_inserter(spans), &Described::group);
          return spans;
      }()) {}

std::string_view DescribedClasses::at(std::uint32_t at) {
    const auto group = spans_.innermost(at, at + 1);
    return group
               ? std::string_view(
                     std::ranges::lower_bound(groups_, document_order(*group), {}, order_of)->type)
               : std::string_view{};
}

TSNode described_by(TSNode at, std::string_view source) {
    for (auto up = parse::parent_of(at); !ts_node_is_null(up); up = parse::parent_of(up)) {
        if (const auto type = group_constant(up, source); !ts_node_is_null(type)) {
            return type;
        }
    }
    return {};
}

std::string made_by_block(TSNode call, std::string_view source, DescribedClasses& described,
                          const FactoryNames& factories) {
    const auto block = is(call, "call") ? field(call, "block") : TSNode{};
    const auto body = ts_node_is_null(block) ? TSNode{} : field(block, "body");
    TSNode last{};
    for (const TSNode child : parse::named_children(body)) {
        if (is(child, "rescue") || is(child, "else") || is(child, "ensure")) {
            return {}; // it may give what that does
        }
        last = ts_node_is_extra(child) ? last : child;
    }
    if (!is(last, "call") || parse::node_text(field(last, "method"), source) != "new") {
        return made_by_factory(last, source, factories);
    }
    const auto type = field(last, "receiver");
    const auto text = parse::node_text(type, source);
    if (is(type, "identifier") && text == kDescribedClass) {
        return std::string(described.at(ts_node_start_byte(call)));
    }
    return std::string(is(type, "constant") || is(type, "scope_resolution") ? text
                                                                            : std::string_view{});
}

void name_described(FileFacts& facts, const std::vector<Described>& groups) {
    auto& refs = facts.refs;
    DescribedClasses described(groups);
    for (std::uint32_t r = 0; !groups.empty() && r < refs.size(); ++r) {
        const auto receiver = facts.str(refs.receiver[r]);
        const bool bare = receiver.empty() && facts.str(refs.name[r]) == kDescribedClass;
        const bool on_it = receiver.starts_with(kDescribedClass) &&
                           (receiver.size() == kDescribedClass.size() ||
                            receiver.substr(kDescribedClass.size()).starts_with("::"));
        const auto at = refs.range[r].bytes.begin;
        const std::string type((bare || on_it) && facts.quoted_at(at) == kNone
                                   ? described.at(at)
                                   : std::string_view{});
        if (type.empty()) {
            continue;
        }
        if (on_it) {
            refs.receiver[r] =
                keep(facts, type + std::string(receiver.substr(kDescribedClass.size())));
            continue;
        }
        const auto cut = type.rfind("::");
        refs.name[r] = keep(facts, cut == std::string::npos ? type : type.substr(cut + 2));
        // Of `::Till` it is the `::`, as where the constant is written itself.
        refs.receiver[r] =
            keep(facts, cut == std::string::npos ? "" : type.substr(0, cut + (cut == 0 ? 2 : 0)));
        refs.receiver_is_path[r] = cut == std::string::npos ? 0 : 1;
        refs.context[r] = RefContext::constant;
    }
}

void type_subject(FileFacts& facts, const std::vector<Described>& groups) {
    const auto names_it = [&](StrRef name) { return facts.str(name) == kSubject; };
    if (groups.empty() || std::ranges::any_of(facts.defs.name, names_it)) {
        return;
    }
    auto& refs = facts.refs;
    DescribedClasses described(groups);
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        const auto hint = facts.str(refs.receiver_type[r]);
        const bool itself = refs.receiver_via[r] == TypeVia::call_result && hint == kSubject;
        const bool through = refs.receiver_via[r] == TypeVia::member_path &&
                             hint.starts_with(kSubject) &&
                             hint.substr(kSubject.size()).starts_with("() ");
        const std::string type(itself || through ? described.at(refs.range[r].bytes.begin)
                                                 : std::string_view{});
        if (type.empty()) {
            continue;
        }
        const auto rest = through ? std::string(hint.substr(kSubject.size() + 2)) : std::string{};
        refs.receiver_type[r] = keep(facts, type + rest);
        refs.receiver_via[r] = through ? TypeVia::member_path : TypeVia::type;
    }
}

std::vector<Described> Collector::described() const {
    std::vector<Described> out;
    for (const RawTest& t : tests_) {
        if (t.kind != TestKind::suite ||
            !(is(t.name, "constant") || is(t.name, "scope_resolution"))) {
            continue;
        }
        out.push_back({.group = {ts_node_start_byte(t.node), ts_node_end_byte(t.node)},
                       .type = std::string(parse::node_text(t.name, source_))});
    }
    std::ranges::sort(out, {}, order_of);
    return out;
}

} // namespace ulsp::analysis::extract::detail
