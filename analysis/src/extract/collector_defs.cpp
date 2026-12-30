// The definition rows of a file: one per name, in document order, each with its
// owner and qualified name.
#include "analysis/extract/block_scopes.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/time_limit.hpp"
#include "argument_counts.hpp"
#include "collector.hpp"
#include "collector_nodes.hpp"
#include "constructors.hpp"
#include "cpp_access.hpp"
#include "cpp_regions.hpp"
#include "def_attributes.hpp"
#include "doc_comments.hpp"
#include "engine/core/one_line.hpp"
#include "function_arity.hpp"
#include "implicit_names.hpp"
#include "interner.hpp"
#include "ruby_visibility.hpp"
#include "rust_attributes.hpp"
#include "rust_macro_items.hpp"
#include "script_blocks.hpp"
#include "signatures.hpp"

#include <algorithm>
#include <cctype>
#include <span>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace ulsp::analysis::extract::detail {

/// A definition whose qualified name would be longer is not one: each level of
/// nesting repeats every name above it, so 20 000 nested functions (280 KB of
/// text) had 400 MB of names. No code is nested a kilobyte of names deep.
static constexpr std::size_t kLongestQualifiedName = 1024;

/// Template arguments as part of a name: however they were wrapped, one text. A string or
/// character literal stays as written.
static std::string one_line(std::string_view text) {
    std::string out;
    char quote = '\0';   // of the literal being read
    bool number = false; // in `1'000` the quote separates digits
    const auto word_at = [&](std::size_t i) {
        return std::isalnum(static_cast<unsigned char>(text[i])) != 0 || text[i] == '_';
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quote != '\0') {
            out += c;
            if (c == '\\' && i + 1 < text.size()) {
                out += text[++i];
            } else if (c == quote) {
                quote = '\0';
            }
            continue;
        }
        const bool starts_number = c >= '0' && c <= '9' && (i == 0 || !word_at(i - 1));
        number = word_at(i) ? number || starts_number : number && c == '\'';
        if (c == '"' || (c == '\'' && !number)) {
            quote = c;
        }
        const bool space = c == ' ' || c == '\n' || c == '\t' || c == '\r';
        if (!space) {
            out += c;
        } else if (!out.ends_with(' ')) {
            out += ' ';
        }
    }
    return out;
}

// Document order, outermost first; one per name span.
void Collector::keep_defs(Rows& rows, bool c_family) {
    // On a tie (same node from tags.scm and the facts query) the tags.scm
    // match comes first; among the facts query's, stable keeps match order.
    std::ranges::stable_sort(defs_, [](const RawDef& a, const RawDef& b) {
        return std::make_tuple(ts_node_start_byte(a.node), ~ts_node_end_byte(a.node),
                               ts_node_start_byte(a.name), a.setter, a.from_rules) <
               std::make_tuple(ts_node_start_byte(b.node), ~ts_node_end_byte(b.node),
                               ts_node_start_byte(b.name), b.setter, b.from_rules);
    });
    const auto guard = c_family ? include_guard(source_) : std::string_view{};
    for (auto& d : defs_) {
        if (d.route != nullptr) {
            rows.kept.push_back(&d); // named by what it serves, not by a node
            continue;
        }
        if ((d.until && ts_node_start_byte(d.node) > until_) || no_defs_.contains(d.node.id)) {
            continue;
        }
        if (d.kind == DefKind::macro && !guard.empty() &&
            parse::node_text(d.name, source_) == guard) {
            continue; // an include guard defines nothing anybody uses
        }
        // `attr_accessor :realm` defines `realm` and `realm=` on one name.
        const auto key = span_key(d.name) | (d.setter || d.assigned ? std::uint64_t{1} << 63U : 0U);
        const auto [it, inserted] =
            rows.by_name_span.try_emplace(key, static_cast<std::uint32_t>(rows.kept.size()));
        if (inserted) {
            rows.kept.push_back(&d);
            rows.by_node_span.try_emplace(span_key(d.node), it->second);
        } else {
            // A second match on the same name contributes what the first lacked.
            RawDef& k = *rows.kept[it->second];
            k.section = k.section || d.section;
            if (k.doc.empty()) {
                k.doc = d.doc;
            }
            k.extension = k.extension || d.extension;
            if (ts_node_is_null(k.receiver)) {
                k.receiver = d.receiver;
            }
            if (ts_node_is_null(k.qualifier)) {
                k.qualifier = d.qualifier;
                k.qualifier_more = d.qualifier_more;
                k.qualifier_cut = d.qualifier_cut;
                k.qualifier_end = d.qualifier_end;
                k.absolute = d.absolute;
                k.prefix = d.prefix;
                k.targets = d.targets;
            }
            // The language's rules know better than generic tags.scm.
            const bool better = d.from_rules == k.from_rules
                                    ? def_kind_rank(d.kind) > def_kind_rank(k.kind)
                                    : d.from_rules;
            if (better) {
                k.kind = d.kind;
                k.from_rules = d.from_rules;
            }
        }
    }
}

/// A line the C preprocessor reads: `#define X`.
static bool is_directive(TSNode node) {
    return std::string_view(ts_node_type(node)).starts_with("preproc_");
}

/// By owner, c_item_block() of what stands in each node asked through: of nested `#if`s, once each.
using ItemBlocks = std::unordered_map<const void*, std::unordered_map<const void*, Span>>;

/// The innermost block of a C or C++ body around `item`, below the body of `owner`, its
/// parent definition's node: all that sees it. Empty for an item in none.
static Span c_item_block(TSNode item, TSNode owner, ItemBlocks& known) {
    auto& blocks = known[owner.id];
    std::vector<const void*> passed;
    Span block{};
    for (auto up = parse::parent_of(item); !ts_node_is_null(up) && !ts_node_eq(up, owner);
         up = parse::parent_of(up)) {
        if (const auto found = blocks.find(up.id); found != blocks.end()) {
            block = found->second;
            break;
        }
        passed.push_back(up.id);
        if (std::string_view(ts_node_type(up)) == "compound_statement") {
            if (!ts_node_eq(parse::parent_of(up), owner)) {
                block = {ts_node_start_byte(up), ts_node_end_byte(up)};
            }
            break;
        }
    }
    for (const void* node : passed) {
        blocks.emplace(node, block);
    }
    return block;
}

/// C++: a function its class declares is a method, body or none; a friend is not the class's.
static bool cpp_member_function(TSNode function) {
    for (auto up = parse::parent_of(function); !ts_node_is_null(up); up = parse::parent_of(up)) {
        const std::string_view type = ts_node_type(up);
        if (type == "friend_declaration" || type == "field_declaration_list") {
            return type == "field_declaration_list";
        }
    }
    return false;
}

/// `load = function load() {}`, `const Row = memo(function Row() {})`: the name of a function or
/// class expression is seen in it alone, and one named as what holds it is that definition.
/// `outer`'s node ends where a plain value does. So is YAML's `defaults: &defaults`.
static bool names_its_holder(TSNode node, DefKind outer_kind, TSNode outer) {
    const std::string_view type = ts_node_type(node);
    if (type == "anchor") {
        return outer_kind == DefKind::variable;
    }
    return (type == "function_expression" || type == "generator_function" || type == "class") &&
           (holds_value(outer_kind) || ts_node_end_byte(node) == ts_node_end_byte(outer));
}

/// C and C++: `struct S { int x; } s, *p;` writes a type out and declares two variables of
/// it. `node` is that type, with a name of its own, and `holder` the declaration.
static bool written_in(TSNode node, TSNode holder) {
    return std::string_view(ts_node_type(node)).ends_with("_specifier") &&
           ts_node_eq(parse::field(holder, "type"), node);
}

/// C: a `typedef` gives the struct, union or enum `node` defines the name it has here
/// (modifier::typedef_).
static bool c_typedef_name(TSNode node, std::string_view name, std::string_view source) {
    if (std::string_view(ts_node_type(node)) == "type_definition" ||
        parse::node_text(node, source).starts_with("typedef")) {
        return true; // `typedef struct { ... } pair;`, `typedef NS_ENUM(long, State) { ... };`
    }
    const auto up = parse::parent_of(node);
    if (ts_node_is_null(up) || std::string_view(ts_node_type(up)) != "type_definition") {
        return false;
    }
    for (const TSNode child : parse::named_children(up)) {
        if (std::string_view(ts_node_type(child)) == "type_identifier" &&
            parse::node_text(child, source) == name) {
            return true;
        }
    }
    return false;
}

void Collector::add_defs(FileFacts& f, Interner& intern, Rows& rows) const {
    auto& defs = f.defs;
    const bool c_family = f.language == "c" || f.language == "cpp";
    std::pmr::vector<std::uint32_t> stack(scratch_);
    auto& ordinals = rows.ordinals;
    std::pmr::unordered_set<std::uint64_t> members(scratch_);
    RubyMethods ruby_methods(source_, other_self_, scratch_);
    CppAccess access(source_);
    const bool counted = counts_arguments(f.language) || f.language == "swift";
    ItemBlocks item_blocks;
    ScriptBlocks script_blocks(f.language, source_);
    const auto groups = f.language == "ruby" ? described() : std::vector<Described>{};
    DescribedClasses classes(groups);
    const auto factories = f.language == "ruby" ? factory_names() : FactoryNames{};
    // Per `kept`: its name was too long to give, or it is inside one whose was.
    std::pmr::vector<bool> unnamed(rows.kept.size(), false, scratch_);
    const DocContext context = doc_context(rows);
    // `int a, b;` is one node with one doc. Its definitions follow each other (keep_defs).
    std::uint64_t asked = 0; // span_key of the last node looked above, no node's at first
    Span above;
    for (std::uint32_t i = 0; i < rows.kept.size(); ++i) {
        parse::TimeLimit::check();
        const RawDef& d = *rows.kept[i];
        rows.ranges.push_back(d.section ? section_range(d.node) : range_of(d.node));
        if (d.kind != DefKind::module) {
            with_macros(rows.ranges.back(), rows.macros, source_);
        }
        // Several names on one node are siblings (`int a, b;`, `case red,
        // green`), unless they spell one path (`namespace a::b`).
        const auto sibling = [&](std::uint32_t k) {
            return !d.path && ts_node_eq(rows.kept[k]->node, d.node);
        };
        // An alias holds nothing: `typedef struct shape { ... } shape_t;` declares `shape`
        // beside `shape_t`, and the fields of `typedef struct { ... } a, *b;` are `a`'s.
        const bool alias = d.kind == DefKind::type && d.route == nullptr &&
                           std::string_view(ts_node_type(d.node)) == "type_definition";
        while (!stack.empty() && (!contains(rows.ranges[stack.back()].bytes, d.node) ||
                                  (!alias && sibling(stack.back())))) {
            stack.pop_back();
        }
        // Nor does a variable or a field hold the type it is declared with.
        const bool beside =
            !stack.empty() &&
            (alias ? sibling(stack.back()) : written_in(d.node, rows.kept[stack.back()]->node));
        const auto held = stack.size() - (beside ? 1 : 0);
        const auto around = held == 0 ? kNone : rows.emitted[stack[held - 1]];
        if (d.route != nullptr) {
            unnamed[i] = !stack.empty() && unnamed[stack.back()];
            stack.push_back(i);
            add_route(f, intern, rows, i, around);
            continue;
        }
        // What a definition without a name holds has no owner to be named
        // under: emitted, it would be the nearest named ancestor's.
        unnamed[i] = !stack.empty() && unnamed[stack.back()];
        auto parent = around;
        while (d.member && parent != kNone && !owns_members(defs.kind[parent])) {
            parent = defs.parent[parent];
        }
        std::string name_text = d.titled
                                    ? title(d.title, d.name, source_)
                                    : std::string(parse::node_text(d.name, source_, d.name_cut));
        const auto special = implicit_name(f.language, d.node, d.name, name_text);
        name_text = special.value_or(std::move(name_text));
        if (around != kNone && !unnamed[i] && f.str(defs.name[around]) == name_text &&
            names_its_holder(d.node, defs.kind[around], rows.def_nodes[around])) {
            if (!given_alone(f, around).empty()) { // `kit.open = function open() {}`
                defs.block[around] = script_blocks.around(d.node, {});
            }
            rows.own.push_back(kNone);
            rows.emitted_count.push_back(1);
            rows.emitted.push_back(around);
            continue;
        }
        if (!d.member && !alias && !d.heading) {
            stack.push_back(i); // what is written in a member's declaration stays around's
        }
        const bool of_a_type = d.kind == DefKind::function && parent != kNone &&
                               names_type(defs.kind[parent]) &&
                               (d.titled || (f.language == "cpp" && cpp_member_function(d.node)));
        const auto kind = of_a_type ? DefKind::method : d.kind;

        name_text += d.setter ? d.rules->setter_suffix : std::string{};
        name_text.insert(0, d.lead.empty() ? std::string{} : std::string(d.lead) + "_");
        name_text = core::one_line(std::move(name_text)); // a quoted name can hold anything
        const StrRef name = intern(name_text);
        auto owner = ts_node_is_null(d.qualifier)
                         ? std::string_view{}
                         : parse::node_text(d.qualifier, source_, d.qualifier_cut);
        if (d.qualifier_end != 0) {
            const auto begin = ts_node_start_byte(d.qualifier);
            owner = source_.substr(begin, d.qualifier_end - begin);
        }
        const bool rooted = !d.rules->qualifier.empty() && owner.starts_with(d.rules->qualifier);
        if (rooted) {
            owner.remove_prefix(d.rules->qualifier.size()); // Ruby `class ::A::B`
        }
        auto named = parent; // what is written in a route is not named after it
        while (named != kNone && defs.kind[named] == DefKind::route) {
            named = defs.parent[named];
        }
        if (d.kind == DefKind::macro && is_directive(d.node)) {
            named = kNone; // the preprocessor knows no scope: `X` in a namespace is `X`
        }
        const bool under = named != kNone && !d.absolute && !rooted;
        std::string q(under ? f.str(defs.qualified_name[named]) : std::string_view{});
        // Between `q` and what follows it: a qualifier's own is the language's.
        const auto* joint = &d.rules->joint(under ? defs.kind[named] : DefKind::class_);
        if (d.prefix) {
            std::string outer(parse::node_text(d.qualifier, source_, d.qualifier_cut));
            if (!q.empty()) {
                outer += d.rules->qualifier;
                outer += q;
            }
            q = std::move(outer);
        } else if (!ts_node_is_null(d.qualifier)) {
            if (!q.empty()) {
                q += *joint;
            }
            q += owner;
            joint = &d.rules->qualifier;
        }
        auto head = head_attributes(d.node, d.name, source_, *d.rules);
        if (f.language == "cpp" && parent != kNone && owns_members(defs.kind[parent])) {
            head.visibility = access.of(d.node);
            if (kind == DefKind::method) {
                head.modifiers |= cpp_virtual(d.node, source_);
            }
        }
        if (f.language == "ruby") {
            ruby_methods.read(d.kind, d.node, d.on_class, parent == kNone, head);
            head.visibility = d.hidden ? Visibility::private_ : head.visibility;
        }
        head.modifiers |= special || implicit_.contains(d.name.id) ? modifier::implicit : 0U;
        const bool look = d.doc.empty() && !d.positional;
        if (look && span_key(d.node) != asked) {
            asked = span_key(d.node);
            above = doc_above(d.node, source_, context);
        }
        const auto doc = look ? above : d.doc;
        const auto emit = [&](TSNode extra) {
            auto qualified = name;
            if (!q.empty() || !ts_node_is_null(d.arguments)) {
                std::string full = q;
                if (!ts_node_is_null(extra)) {
                    full += *joint;
                    full += parse::node_text(extra, source_);
                }
                full += full.empty() ? std::string_view{} : std::string_view(*joint);
                full += name_text;
                full += ts_node_is_null(d.arguments)
                            ? std::string{}
                            : one_line(parse::node_text(d.arguments, source_));
                if (full.size() > kLongestQualifiedName) {
                    unnamed[i] = true;
                    return;
                }
                qualified = intern(core::one_line(std::move(full)));
            }
            const bool script = f.language == "typescript" || f.language == "tsx";
            const auto key = definition_key(qualified, kind);
            if (d.member && !members.insert(key).second) {
                return; // Ruby's `@radius = 2` after `@radius = 1`: the first declares it
            }
            defs.kind.push_back(kind);
            rows.def_nodes.push_back(d.node);
            defs.name.push_back(name);
            defs.qualified_name.push_back(qualified);
            defs.range.push_back(rows.ranges[i]);
            defs.name_range.push_back(range_of(d.name, source_, d.name_cut));
            defs.signature.push_back(signature_span(d.node, d.name, source_));
            defs.doc.push_back(doc);
            defs.visibility.push_back(d.positional ? Visibility::public_ : head.visibility);
            defs.modifiers.push_back(head.modifiers);
            defs.parent.push_back(parent);
            defs.ordinal.push_back(ordinals[key]++);
            const auto told = f.language != "ruby" ? std::string(rust_aliased(d.node, source_))
                              : d.heading          ? factory_makes(d.node, source_)
                                          : made_by_block(d.node, source_, classes, factories);
            defs.type.push_back(told.empty() ? StrRef{} : intern(told)); // else Tier 3's
            if (f.language == "rust" && rust_conditional(d.node, source_)) {
                defs.modifiers.back() |= modifier::conditional;
            }
            const auto moved = f.language == "rust" && d.kind == DefKind::module
                                   ? rust_relocated(d.node, source_)
                                   : std::nullopt;
            if (moved) {
                defs.modifiers.back() |= modifier::relocated;
            }
            if (f.language == "rust" && (d.kind == DefKind::module || d.kind == DefKind::macro) &&
                rust_exported(d.node, source_)) {
                defs.modifiers.back() |= modifier::exported;
            }
            if (f.language == "rust" && d.kind == DefKind::macro &&
                rust_writes_no_item(d.node, source_)) {
                defs.modifiers.back() |= modifier::inert;
            }
            if (std::string_view(ts_node_type(d.node)) == "trait_declaration") {
                defs.modifiers.back() |= modifier::mixin;
            }
            if (d.handed) {
                defs.modifiers.back() |= modifier::handed;
            }
            if (f.language == "python" && names_type(kind) && under_a_decorator(d.node)) {
                defs.modifiers.back() |= modifier::given;
            }
            if (script && kind == DefKind::module &&
                std::string_view(ts_node_type(d.name)) == "string_fragment") {
                defs.modifiers.back() |= modifier::partial; // `declare module "bun" { }`
            } else if (script && parent != kNone && defs.kind[parent] == DefKind::module &&
                       f.ambient_module(parent) != kNone) {
                defs.modifiers.back() |= modifier::exported; // all that is in one is
            }
            if (f.language == "c" && names_type(kind) && kind != DefKind::type &&
                c_typedef_name(d.node, name_text, source_)) {
                defs.modifiers.back() |= modifier::typedef_;
            }
            // Kotlin: any `fun R.m()`, its receiver spelled by @receiver where one
            // name says it (plugins/kotlin/queries/facts.scm).
            if (d.extension ||
                (f.language == "kotlin" && !ts_node_is_null(parse::field(d.node, "receiver")))) {
                defs.modifiers.back() |= modifier::receiver;
            }
            if (f.language == "kotlin" && !ts_node_is_null(d.receiver) &&
                narrowed(d.node, d.receiver, source_)) {
                defs.modifiers.back() |= modifier::narrowed;
            }
            defs.receiver.push_back(intern(
                moved ? *moved : receiver_of(f.language, kind, d.node, d.receiver, source_)));
            const auto outer = parent == kNone ? TSNode{} : rows.def_nodes[parent];
            defs.block.push_back(f.language == "rust" ? rust_item_block(d.node, outer)
                                 : c_family && parent != kNone
                                     ? c_item_block(d.node, outer, item_blocks)
                                     : script_blocks.around(d.node, outer));
            const bool kotlin =
                f.language == "kotlin" && (kind == DefKind::function || kind == DefKind::type);
            auto called =
                kind == DefKind::method || script || kotlin
                    ? parameters_of(f.language, d.node, source_, defs.name_range.back().bytes.begin)
                    : std::string{};
            if (called.empty()) {
                called = f.language == "rust" && kind == DefKind::macro
                             ? std::string(rust_hands_on(d.node, source_))
                         : named_by_arity(f.language)
                             ? function_takes(f.language, kind, d.node, source_)
                             : arguments_told(f.language, d.node, source_);
            }
            defs.parameters.push_back(intern(called));
            if (counted && (callable(kind) || record_component(d.node))) {
                add_function(f.arity.edit(), static_cast<std::uint32_t>(defs.size() - 1), d.node,
                             {.language = f.language, .source = source_, .extension = d.extension});
            }
        };
        const auto first = static_cast<std::uint32_t>(defs.size());
        if (unnamed[i]) {
            // nothing: see `unnamed`
        } else if (d.member) {
            emit(d.qualifier_more);
            if (first != defs.size() && parent != around && !d.assigned) {
                rows.member_rows.push_back(first);
            }
        } else if (d.targets) {
            for (const TSNode target : parse::named_children(d.qualifier_more)) {
                if (!ts_node_is_extra(target) && !zero_width(target)) {
                    emit(target);
                }
            }
        } else {
            emit(d.qualifier_more);
        }
        rows.own.push_back(first == defs.size() ? kNone : first);
        rows.emitted_count.push_back(std::max(1U, static_cast<std::uint32_t>(defs.size()) - first));
        rows.emitted.push_back(d.member ? around : first == defs.size() ? parent : first);
    }
}

} // namespace ulsp::analysis::extract::detail
