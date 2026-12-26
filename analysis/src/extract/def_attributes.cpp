#include "def_attributes.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "analysis/support/strings.hpp"
#include "interner.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <string>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

// Head scans stop here: a definition's head is a handful of tokens, and a
// pathological one (a decorator with a huge argument) must not cost more.
constexpr int kMaxHeadTokens = 64;

TSNode body_of(TSNode def) {
    TSNode body = ts_node_child_by_field_name(def, "body", 4);
    if (ts_node_is_null(body)) {
        const TSNode value = ts_node_child_by_field_name(def, "value", 5);
        if (!ts_node_is_null(value)) {
            body = ts_node_child_by_field_name(value, "body", 4);
        }
    }
    return body;
}

// Ruby's class methods: `def self.load`, and `def load` in `class << self`.
bool ruby_singleton(TSNode def) {
    const std::string_view type = ts_node_type(def);
    if (type != "method") {
        return type == "singleton_method";
    }
    auto around = parse::parent_of(def);
    if (!ts_node_is_null(around) && std::string_view(ts_node_type(around)) == "body_statement") {
        around = parse::parent_of(around);
    }
    return !ts_node_is_null(around) && std::string_view(ts_node_type(around)) == "singleton_class";
}

void apply_keyword(std::string_view token, const ExtractionRules& rules, HeadAttributes& out) {
    for (const auto& k : rules.keywords) {
        if (k.token == token) {
            if (k.visibility != Visibility::unspecified) {
                out.visibility = k.visibility;
            }
            out.modifiers = static_cast<std::uint16_t>(out.modifiers | k.modifiers);
        }
    }
}

// Visits leaf tokens of `root` in document order that start before `limit`,
// skipping every `body` below the root: `typedef struct { const char* s; } X`
// has its name after the body, and a keyword in there modifies a member, not X.
void scan_head(TSNode root, std::uint32_t limit, std::string_view source,
               const ExtractionRules& rules, HeadAttributes& out) {
    parse::TreeCursor cursor(root);
    for (int budget = kMaxHeadTokens; budget > 0;) {
        const TSNode node = cursor.node();
        if (ts_node_start_byte(node) >= limit) {
            return;
        }
        const char* field = ts_tree_cursor_current_field_name(cursor.get());
        const bool body = field != nullptr && std::string_view(field) == "body";
        if (!body && ts_tree_cursor_goto_first_child(cursor.get())) {
            continue;
        }
        if (!body) {
            --budget; // a leaf: a token
            apply_keyword(parse::node_text(node, source), rules, out);
        }
        // Next in document order: a sibling, else an ancestor's sibling; past the root, done.
        while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                return;
            }
        }
    }
}

} // namespace

namespace {

bool is(TSNode node, std::string_view type) {
    return !ts_node_is_null(node) && type == ts_node_type(node);
}

/// The argument a module's name is the last of: all of `Web::Helpers`.
TSNode ruby_argument(TSNode name) {
    for (auto around = parse::parent_of(name); is(around, "scope_resolution");
         around = parse::parent_of(name)) {
        name = around;
    }
    return name;
}

/// `include`, `prepend` or `extend`, called or sent; empty for the superclass.
std::string_view ruby_mixes(TSNode argument, std::string_view source) {
    const auto list = parse::parent_of(argument);
    if (!is(list, "argument_list")) {
        return {};
    }
    const auto call = parse::parent_of(list);
    const auto method = parse::node_text(ts_node_child_by_field_name(call, "method", 6), source);
    if (const auto first = ts_node_named_child(list, 0); is(first, "simple_symbol")) {
        return parse::node_text(first, source).substr(1); // `send(:include, M)`
    }
    return method;
}

} // namespace

TSNode ruby_mixed_into(TSNode name, std::string_view source) {
    const auto argument = ruby_argument(name);
    const auto mixes = ruby_mixes(argument, source);
    if (mixes != "include" && mixes != "prepend" && mixes != "extend") {
        return {};
    }
    const auto on =
        ts_node_child_by_field_name(parse::parent_of(parse::parent_of(argument)), "receiver", 8);
    return is(on, "constant") || is(on, "scope_resolution") ? on : TSNode{};
}

std::uint8_t ruby_mixin(TSNode name, std::string_view source, bool extended) {
    const auto module = ruby_argument(name); // of `Web::Helpers` the last name is the base
    const auto mixes = ruby_mixes(module, source);
    if (mixes.empty()) {
        return static_cast<std::uint8_t>(Mixin::none); // the superclass
    }
    const bool first = mixes == "prepend";
    extended = extended || mixes == "extend";
    const auto kind = extended ? (first ? Mixin::extended_first : Mixin::extended)
                      : first  ? Mixin::prepended
                               : Mixin::included;
    const auto after = parse::siblings_after(module);
    const auto next =
        std::ranges::find_if(after, [&](TSNode sibling) { return !is(sibling, "comment"); });
    const bool listed =
        next != after.end() && (is(*next, "constant") || is(*next, "scope_resolution"));
    return static_cast<std::uint8_t>(static_cast<std::uint8_t>(kind) |
                                     (listed ? kMixinListed : 0U));
}

Span signature_span(TSNode def, TSNode name, std::string_view source) {
    const auto begin = ts_node_start_byte(def);
    auto end = ts_node_end_byte(def);
    const TSNode body = body_of(def);
    if (!ts_node_is_null(body) && ts_node_start_byte(body) > begin) {
        end = ts_node_start_byte(body);
        // A comment between the head and the body is not part of the head.
        const auto after_name = ts_node_end_byte(name);
        for (const TSNode child : parse::children(def)) {
            const auto start = ts_node_start_byte(child);
            if (start >= end) {
                break;
            }
            if (start >= after_name &&
                std::string_view(ts_node_type(child)).find("comment") != std::string_view::npos) {
                end = start;
                break;
            }
        }
    } else {
        const auto newline = source.find('\n', begin);
        if (newline != std::string_view::npos && newline < end) {
            end = static_cast<std::uint32_t>(newline);
        }
    }
    while (end > begin && std::isspace(static_cast<unsigned char>(source[end - 1])) != 0) {
        --end;
    }
    return {begin, end};
}

HeadAttributes head_attributes(TSNode def, TSNode name, std::string_view source,
                               const ExtractionRules& rules) {
    HeadAttributes out;
    if (!rules.keywords.empty()) {
        scan_head(def, ts_node_start_byte(name), source, rules, out);
        for (TSNode wrapper = parse::parent_of(def); !ts_node_is_null(wrapper);
             wrapper = parse::parent_of(wrapper)) {
            const std::string_view type = ts_node_type(wrapper);
            if (std::ranges::find(rules.wrappers, type) == rules.wrappers.end()) {
                break;
            }
            scan_head(wrapper, ts_node_start_byte(def), source, rules, out);
        }
    }
    if (ruby_singleton(def)) {
        out.modifiers = static_cast<std::uint16_t>(out.modifiers | modifier::static_);
    }
    if (out.visibility == Visibility::unspecified) {
        const auto text = parse::node_text(name, source);
        if (!text.empty()) {
            switch (rules.name_visibility) {
            case NameVisibility::capitalized_is_public:
                out.visibility = std::isupper(static_cast<unsigned char>(text.front())) != 0
                                     ? Visibility::public_
                                     : Visibility::private_;
                break;
            case NameVisibility::underscore_is_private:
                if (text.starts_with('_') && !text.ends_with("__")) {
                    out.visibility = Visibility::private_;
                }
                break;
            case NameVisibility::none:
                break;
            }
        }
    }
    return out;
}

std::string_view unquote(std::string_view text) {
    for (const std::string_view q : {"\"\"\"", "'''"}) {
        if (text.size() >= 6 && text.starts_with(q) && text.ends_with(q)) {
            return text.substr(3, text.size() - 6);
        }
    }
    if (text.size() >= 2) {
        const char open = text.front();
        const char close = text.back();
        if ((open == '"' || open == '\'' || open == '`') && close == open) {
            return text.substr(1, text.size() - 2);
        }
        if (open == '<' && close == '>') {
            return text.substr(1, text.size() - 2);
        }
    }
    return text;
}

void mark_scopes(std::pmr::vector<Span>& scopes, Visibility visibility, Defs& defs) {
    std::ranges::sort(scopes, {}, &Span::begin);
    std::size_t merged = 0;
    for (const auto s : scopes) { // nested regions (a namespace in a namespace) fold into one
        if (merged != 0 && s.begin < scopes[merged - 1].end) {
            scopes[merged - 1].end = std::max(scopes[merged - 1].end, s.end);
        } else {
            scopes[merged++] = s;
        }
    }
    scopes.resize(merged);
    std::size_t k = 0;
    for (std::size_t d = 0; d < defs.size(); ++d) {
        const auto at = defs.range[d].bytes;
        while (k < scopes.size() && scopes[k].end <= at.begin) {
            ++k;
        }
        // A wider scope undoes no narrower word: `static` in `extern "C" { }`.
        const bool narrower =
            visibility == Visibility::global && defs.visibility[d] != Visibility::unspecified;
        if (!narrower && k < scopes.size() && scopes[k].begin <= at.begin &&
            at.end <= scopes[k].end) {
            defs.visibility[d] = visibility;
        }
    }
}

Range range_of(TSNode node, std::uint32_t skip, std::uint32_t keep, std::string_view source) {
    const auto start = ts_node_start_point(node);
    auto end = ts_node_end_point(node);
    auto end_byte = ts_node_end_byte(node);
    if (keep != 0 && !source.empty()) {
        end_byte = std::min(end_byte, ts_node_start_byte(node) + skip + keep);
        // Walk only the retained prefix, never the source before this node.
        end = start;
        for (const char byte :
             source.substr(ts_node_start_byte(node), end_byte - ts_node_start_byte(node))) {
            if (byte == '\n') {
                ++end.row;
                end.column = 0;
            } else {
                ++end.column;
            }
        }
    }
    return {.bytes = {ts_node_start_byte(node) + skip, end_byte},
            .start_line = start.row,
            .start_col = start.column + skip,
            .end_line = end.row,
            .end_col = end.column};
}

Range section_range(TSNode node) {
    auto range = range_of(node);
    const std::string_view type = ts_node_type(node);
    const auto after = parse::siblings_after(node);
    const auto next = std::ranges::find(
        after, type, [](TSNode sibling) { return std::string_view(ts_node_type(sibling)); });
    if (next == after.end()) {
        const auto parent = parse::parent_of(node);
        range.bytes.end = ts_node_end_byte(parent);
        const auto point = ts_node_end_point(parent);
        range.end_line = point.row;
        range.end_col = point.column;
    } else {
        range.bytes.end = ts_node_start_byte(*next);
        const auto point = ts_node_start_point(*next);
        range.end_line = point.row;
        range.end_col = point.column;
    }
    return range;
}

namespace {

TSNode elixir_child(TSNode node, std::string_view type) {
    if (!ts_node_is_null(node)) {
        for (const TSNode child : parse::named_children(node)) {
            if (is(child, type)) {
                return child;
            }
        }
    }
    return {};
}

TSNode elixir_first(TSNode node) {
    return ts_node_is_null(node) ? TSNode{} : ts_node_named_child(node, 0);
}

std::string_view elixir_operator(TSNode node, std::string_view source) {
    return parse::node_text(ts_node_child_by_field_name(node, "operator", 8), source);
}

using ElixirParameters = StringMap<std::string_view>;

ElixirParameters elixir_parameters(TSNode function, std::string_view source) {
    ElixirParameters types;
    auto head = elixir_first(elixir_child(function, "arguments"));
    if (is(head, "binary_operator") && elixir_operator(head, source) == "when") {
        head = ts_node_child_by_field_name(head, "left", 4);
    }
    const auto parameters = elixir_child(head, "arguments");
    if (ts_node_is_null(parameters)) {
        return types;
    }
    for (const TSNode parameter : parse::named_children(parameters)) {
        if (!is(parameter, "binary_operator") || elixir_operator(parameter, source) != "=") {
            continue;
        }
        auto value = ts_node_child_by_field_name(parameter, "left", 4);
        auto name = ts_node_child_by_field_name(parameter, "right", 5);
        if (is(value, "identifier")) {
            std::swap(value, name);
        }
        if (!is(name, "identifier") || !is(value, "map")) {
            continue;
        }
        const auto module = elixir_first(elixir_child(value, "struct"));
        if (!is(module, "alias")) {
            continue;
        }
        const auto [entry, added] = types.try_emplace(std::string(parse::node_text(name, source)),
                                                      parse::node_text(module, source));
        if (!added) {
            entry->second = {}; // two patterns for one name are not one proof
        }
    }
    if (types.empty()) {
        return types;
    }
    // A second occurrence in the head can bind the same name without the
    // struct proof. Do not let the recognized pattern hide that occurrence.
    StringMap<std::uint32_t> occurrences;
    std::vector<TSNode> head_nodes{parameters};
    while (!head_nodes.empty()) {
        const auto node = head_nodes.back();
        head_nodes.pop_back();
        if (is(node, "identifier")) {
            ++occurrences[std::string(parse::node_text(node, source))];
        }
        for (const TSNode child : parse::named_children(node)) {
            head_nodes.push_back(child);
        }
    }
    for (auto& [name, type] : types) {
        if (occurrences[name] != 1) {
            type = {};
        }
    }
    // One walk per function, not per field read. Reject binding patterns in
    // the body, including case/with/for patterns and anonymous-function scopes.
    std::vector<std::pair<TSNode, bool>> pending{{function, false}};
    while (!pending.empty()) {
        const auto [node, binding] = pending.back();
        pending.pop_back();
        if (ts_node_eq(node, head)) {
            continue;
        }
        if (is(node, "anonymous_function")) {
            return {}; // fn parameters can shadow names in their body
        }
        if (binding && is(node, "identifier")) {
            if (const auto found = types.find(parse::node_text(node, source));
                found != types.end()) {
                found->second = {};
            }
        }
        const bool binary = is(node, "binary_operator");
        const auto op = binary ? elixir_operator(node, source) : std::string_view{};
        const bool assigns = (binary && (op == "=" || op == "<-")) || is(node, "stab_clause");
        const auto left = assigns ? ts_node_child_by_field_name(node, "left", 4) : TSNode{};
        for (const TSNode child : parse::named_children(node)) {
            pending.emplace_back(child,
                                 binding || (!ts_node_is_null(left) && ts_node_eq(child, left)));
        }
    }
    return types;
}

bool elixir_literal_owner(TSNode name, std::string_view receiver, std::string_view source) {
    auto around = parse::parent_of(name);
    if (is(around, "dot")) {
        const auto left = ts_node_child_by_field_name(around, "left", 4);
        return is(left, "alias") && parse::node_text(left, source) == receiver;
    }
    // Stop at the nearest map: an outer struct cannot type an inner map's key.
    for (int depth = 0; depth < 5 && !ts_node_is_null(around); ++depth) {
        if (is(around, "map")) {
            const auto module = elixir_first(elixir_child(around, "struct"));
            return is(module, "alias") && parse::node_text(module, source) == receiver;
        }
        around = parse::parent_of(around);
    }
    return false;
}

} // namespace

void elixir_receiver_types(FileFacts& facts, std::span<const TSNode> defs,
                           std::span<const TSNode> refs, std::string_view source,
                           Interner& intern) {
    if (facts.language != "elixir") {
        return;
    }
    std::vector<std::uint32_t> functions(facts.defs.size(), kNone);
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        functions[d] = facts.defs.kind[d] == DefKind::function ? d
                       : facts.defs.parent[d] == kNone         ? kNone
                                                               : functions[facts.defs.parent[d]];
    }
    std::map<std::uint32_t, ElixirParameters> parameters;
    for (std::size_t r = 0; r < refs.size(); ++r) {
        if (facts.refs.context[r] != RefContext::read) {
            continue;
        }
        facts.refs.receiver_type[r] = {};
        facts.refs.receiver_via[r] = TypeVia::none;
        // Interner may grow facts.strings, so retain no view of its bytes.
        const std::string receiver(facts.str(facts.refs.receiver[r]));
        std::string_view type;
        if (receiver.empty()) {
            continue;
        }
        if (elixir_literal_owner(refs[r], receiver, source)) {
            type = receiver;
        } else if (const auto enclosing = facts.refs.enclosing[r]; enclosing != kNone) {
            const auto function = functions[enclosing];
            if (function != kNone) {
                const auto [entry, added] = parameters.try_emplace(function);
                if (added) {
                    entry->second = elixir_parameters(defs[function], source);
                }
                if (const auto found = entry->second.find(receiver); found != entry->second.end()) {
                    type = found->second;
                }
            }
        }
        facts.refs.receiver_type[r] = type.empty() ? StrRef{} : intern(type);
        facts.refs.receiver_via[r] = type.empty() ? TypeVia::none : TypeVia::type;
    }
}

} // namespace ulsp::analysis::extract::detail
