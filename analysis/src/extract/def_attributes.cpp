#include "def_attributes.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "doc_comments.hpp"

#include <algorithm>
#include <cctype>
#include <ranges>

namespace ulsp::analysis::extract::detail {
namespace {

// Head scans stop here: a definition's head is a handful of tokens, and a
// pathological one (a decorator with a huge argument) must not cost more.
constexpr int kMaxHeadTokens = 64;

bool is(TSNode node, std::string_view type) {
    return !ts_node_is_null(node) && type == ts_node_type(node);
}

TSNode body_of(TSNode def) {
    TSNode body = parse::field(def, "body");
    if (ts_node_is_null(body)) {
        const TSNode value = parse::field(def, "value");
        if (!ts_node_is_null(value)) {
            body = parse::field(value, "body");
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
            out.modifiers |= k.modifiers;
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
        if (is(node, "access_qualifier") && parse::node_text(node, source) != "[this]") {
            out.visibility = Visibility::package; // Scala's `private[shop]`, by the word before
        }
        if (!body && ts_tree_cursor_goto_first_child(cursor.get())) {
            continue;
        }
        if (!body) {
            --budget; // a leaf: a token
            // Swift's `class Till {}` is one, and its `class func open()` is of the class.
            if (field == nullptr || std::string_view(field) != "declaration_kind") {
                apply_keyword(parse::node_text(node, source), rules, out);
            }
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
    const auto method = parse::node_text(parse::field(call, "method"), source);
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
    const auto on = parse::field(parse::parent_of(parse::parent_of(argument)), "receiver");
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

std::uint8_t mixed_in(std::string_view language, TSNode name) {
    const auto around = parse::parent_of(name);
    bool mixed = (language == "php" && is(around, "use_declaration")) ||
                 (language == "dart" && is(around, "mixins"));
    if (language == "java") { // `implements a.Till<Row>, Lamp`
        constexpr int kDeepest = 4;
        auto list = around;
        for (int i = 0; i < kDeepest && !ts_node_is_null(list) && !is(list, "type_list"); ++i) {
            list = parse::parent_of(list);
        }
        mixed = is(list, "type_list");
    }
    return static_cast<std::uint8_t>(mixed ? Mixin::included : Mixin::none);
}

Modifiers asked_for(std::string_view language, TSNode def) {
    const auto type = std::string_view(ts_node_type(def));
    // Dart's `void open();` of a class; one with a body is a `method_signature` beside it.
    const auto dart = [&] {
        const auto head = ts_node_child(def, 0); // `external` and `static` stand before it
        return type == "declaration" &&
               (is(head, "function_signature") || is(head, "getter_signature") ||
                is(head, "setter_signature") || is(head, "operator_signature"));
    };
    const bool asked =
        (language == "scala" && type.ends_with("_declaration")) || (language == "dart" && dart());
    return asked ? modifier::abstract_ : Modifiers{0};
}

std::uint8_t script_mark(TSNode name, RefContext context, bool checks) {
    if (!checks && context != RefContext::inherit) {
        return 0;
    }
    auto whole = name;
    auto around = parse::parent_of(name);
    if (is(around, "member_expression")) { // `extends api.Base`
        whole = around;
        around = parse::parent_of(around);
    }
    const bool base = context == RefContext::inherit &&
                      (is(around, "extends_clause") || is(around, "class_heritage"));
    const bool checked = context == RefContext::read && is(around, "binary_expression") &&
                         is(parse::field(around, "operator"), "instanceof") &&
                         ts_node_eq(parse::field(around, "right"), whole);
    return base || checked ? kBaseValue : std::uint8_t{0};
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
        if (!rules.annotations.empty()) {
            for (const TSNode before : std::views::reverse(parse::siblings_before(def))) {
                if (std::ranges::find(rules.annotations, ts_node_type(before)) !=
                    rules.annotations.end()) {
                    scan_head(before, ts_node_end_byte(before), source, rules, out);
                } else if (!is_comment(before)) {
                    break;
                }
            }
        }
    }
    if (ruby_singleton(def)) {
        out.modifiers |= modifier::static_;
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

Range range_of(TSNode node) {
    const auto start = ts_node_start_point(node);
    const auto end = ts_node_end_point(node);
    return {.bytes = {ts_node_start_byte(node), ts_node_end_byte(node)},
            .start_line = start.row,
            .start_col = start.column,
            .end_line = end.row,
            .end_col = end.column};
}

Range range_of(TSNode node, std::string_view source, parse::Cut cut) {
    auto range = range_of(node);
    range.bytes.begin += cut.front;
    range.start_col += cut.front;
    range.bytes.end -= cut.back;
    // Elixir's `age:` and the end of its line are one token.
    const auto left = source.substr(range.bytes.end, cut.back);
    if (const auto lines = std::ranges::count(left, '\n'); lines != 0) {
        const auto line = source.substr(0, range.bytes.end).rfind('\n');
        range.end_line -= static_cast<std::uint32_t>(lines);
        range.end_col = range.bytes.end -
                        static_cast<std::uint32_t>(line == std::string_view::npos ? 0 : line + 1);
    } else {
        range.end_col -= cut.back;
    }
    return range;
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

void with_macros(Range& at, std::span<const parse::MacroSpan> macros, std::string_view source) {
    auto next = std::ranges::lower_bound(macros, at.bytes.begin, {}, &parse::MacroSpan::begin);
    while (next != macros.begin()) {
        const auto macro = *--next;
        if (macro.end > at.bytes.begin) {
            return;
        }
        const auto between = source.substr(macro.end, at.bytes.begin - macro.end);
        if (between.find_first_not_of(" \t\r\n") != std::string_view::npos) {
            return; // nearly always, at once: the macro may be the whole file away
        }
        const auto lines = std::ranges::count(between, '\n');
        if (lines > (macro.kind == parse::MacroSpan::Kind::word ? 1 : 0)) {
            return;
        }
        const auto line = source.substr(0, macro.begin).rfind('\n');
        at.bytes.begin = macro.begin;
        at.start_line -= static_cast<std::uint32_t>(lines);
        at.start_col =
            macro.begin - static_cast<std::uint32_t>(line == std::string_view::npos ? 0 : line + 1);
    }
}

} // namespace ulsp::analysis::extract::detail
