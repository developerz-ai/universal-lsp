// The definition rows of a file: one per name, in document order, each with its
// owner and qualified name.
#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "collector.hpp"
#include "collector_nodes.hpp"
#include "def_attributes.hpp"
#include "interner.hpp"
#include "java_parameters.hpp"
#include "ruby_functions.hpp"
#include "rust_attributes.hpp"

#include <algorithm>
#include <cctype>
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
void Collector::keep_defs(Rows& rows) {
    // On a tie (same node from tags.scm and the facts query) the tags.scm
    // match comes first; among the facts query's, stable keeps match order.
    std::ranges::stable_sort(defs_, [](const RawDef& a, const RawDef& b) {
        return std::make_tuple(ts_node_start_byte(a.node), ~ts_node_end_byte(a.node),
                               ts_node_start_byte(a.name), a.setter, a.from_rules) <
               std::make_tuple(ts_node_start_byte(b.node), ~ts_node_end_byte(b.node),
                               ts_node_start_byte(b.name), b.setter, b.from_rules);
    });
    for (auto& d : defs_) {
        if (d.route != nullptr) {
            rows.kept.push_back(&d); // named by what it serves, not by a node
            continue;
        }
        // `attr_accessor :realm` defines `realm` and `realm=` on one name.
        const auto key = span_key(d.name) | (d.setter ? std::uint64_t{1} << 63U : 0U);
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
                k.qualifier_at = d.qualifier_at;
                k.absolute = d.absolute;
                k.prefix = d.prefix;
                k.targets = d.targets;
            }
            if (d.from_rules && !k.from_rules) {
                k.kind = d.kind; // the language's rules know better than generic tags.scm
                k.from_rules = true;
            }
        }
    }
}

/// The innermost `block` around a Rust item, below `owner` (its parent definition's
/// node; null at the top): all that sees it. Empty for an item in no block.
static Span rust_item_block(TSNode item, TSNode owner) {
    for (auto up = parse::parent_of(item); !ts_node_is_null(up) && !ts_node_eq(up, owner);
         up = parse::parent_of(up)) {
        if (std::string_view(ts_node_type(up)) == "block") {
            return {ts_node_start_byte(up), ts_node_end_byte(up)};
        }
    }
    return {};
}

void Collector::add_defs(FileFacts& f, Interner& intern, Rows& rows) const {
    auto& defs = f.defs;
    std::pmr::vector<std::uint32_t> stack(scratch_);
    auto& ordinals = rows.ordinals;
    std::pmr::unordered_set<std::uint64_t> members(scratch_);
    std::pmr::unordered_set<std::uint32_t> module_functions(scratch_); // Ruby: where each starts
    // Per `kept`: its name was too long to give, or it is inside one whose was.
    std::pmr::vector<bool> unnamed(rows.kept.size(), false, scratch_);
    for (std::uint32_t i = 0; i < rows.kept.size(); ++i) {
        const RawDef& d = *rows.kept[i];
        rows.ranges.push_back(d.section ? section_range(d.node) : range_of(d.node));
        // Several names on one node are siblings (`int a, b;`, `case red,
        // green`), unless they spell one path (`namespace a::b`).
        while (!stack.empty() && (!contains(rows.ranges[stack.back()].bytes, d.node) ||
                                  (!d.path && ts_node_eq(rows.kept[stack.back()]->node, d.node)))) {
            stack.pop_back();
        }
        const auto around = stack.empty() ? kNone : rows.emitted[stack.back()];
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
        if (!d.member) {
            stack.push_back(i); // what is written in a member's declaration stays around's
        }

        std::string name_text(parse::node_text(d.name, source_).substr(d.name_at));
        name_text += d.setter ? d.rules->setter_suffix : std::string{};
        const StrRef name = intern(name_text);
        auto owner = ts_node_is_null(d.qualifier)
                         ? std::string_view{}
                         : parse::node_text(d.qualifier, source_).substr(d.qualifier_at);
        const bool rooted = !d.rules->qualifier.empty() && owner.starts_with(d.rules->qualifier);
        if (rooted) {
            owner.remove_prefix(d.rules->qualifier.size()); // Ruby `class ::A::B`
        }
        auto named = parent; // what is written in a route is not named after it
        while (named != kNone && defs.kind[named] == DefKind::route) {
            named = defs.parent[named];
        }
        std::string q(named != kNone && !d.absolute && !rooted ? f.str(defs.qualified_name[named])
                                                               : std::string_view{});
        if (d.prefix) {
            std::string outer(parse::node_text(d.qualifier, source_).substr(d.qualifier_at));
            if (!q.empty()) {
                outer += d.rules->qualifier;
                outer += q;
            }
            q = std::move(outer);
        } else if (!ts_node_is_null(d.qualifier)) {
            if (!q.empty()) {
                q += d.rules->qualifier;
            }
            q += owner;
        }
        auto head = head_attributes(d.node, d.name, source_, *d.rules);
        if (f.language == "ruby") {
            if (d.kind == DefKind::module) {
                ruby_module_functions(d.node, source_, module_functions);
            } else if (d.kind == DefKind::method &&
                       module_functions.contains(ts_node_start_byte(d.node))) {
                head.modifiers = static_cast<std::uint16_t>(head.modifiers | modifier::static_);
            }
        }
        const auto emit = [&](TSNode extra) {
            auto qualified = name;
            if (!q.empty() || !ts_node_is_null(d.arguments)) {
                std::string full = q;
                if (!ts_node_is_null(extra)) {
                    full += d.rules->qualifier;
                    full += parse::node_text(extra, source_);
                }
                full += full.empty() ? std::string_view{} : std::string_view(d.rules->qualifier);
                full += name_text;
                full += ts_node_is_null(d.arguments)
                            ? std::string{}
                            : one_line(parse::node_text(d.arguments, source_));
                if (full.size() > kLongestQualifiedName) {
                    unnamed[i] = true;
                    return;
                }
                qualified = intern(full);
            }
            const auto key = definition_key(qualified, d.kind);
            if (d.member && !members.insert(key).second) {
                return; // Ruby's `@radius = 2` after `@radius = 1`: the first declares it
            }
            defs.kind.push_back(d.kind);
            rows.def_nodes.push_back(d.node);
            defs.name.push_back(name);
            defs.qualified_name.push_back(qualified);
            defs.range.push_back(rows.ranges[i]);
            defs.name_range.push_back(range_of(d.name, d.name_at));
            defs.signature.push_back(signature_span(d.node, d.name, source_));
            defs.doc.push_back(d.doc);
            defs.visibility.push_back(d.positional ? Visibility::public_ : head.visibility);
            defs.modifiers.push_back(head.modifiers);
            defs.parent.push_back(parent);
            defs.ordinal.push_back(ordinals[key]++);
            defs.type.emplace_back(); // Tier 3 fills it (types/annotate)
            if (f.language == "rust" && rust_conditional(d.node, source_)) {
                defs.modifiers.back() =
                    static_cast<std::uint16_t>(defs.modifiers.back() | modifier::conditional);
            }
            if (const auto moved = f.language == "rust" && d.kind == DefKind::module
                                       ? rust_relocated(d.node, source_)
                                       : RustPath::none;
                moved != RustPath::none) {
                defs.modifiers.back() =
                    static_cast<std::uint16_t>(defs.modifiers.back() | modifier::relocated |
                                               (moved == RustPath::beside ? modifier::beside : 0U));
            }
            if (d.handed) {
                defs.modifiers.back() =
                    static_cast<std::uint16_t>(defs.modifiers.back() | modifier::handed);
            }
            // Kotlin: any `fun R.m()`, its receiver spelled by @receiver where one
            // name says it (plugins/kotlin/queries/facts.scm).
            if (d.extension ||
                (f.language == "kotlin" &&
                 !ts_node_is_null(ts_node_child_by_field_name(d.node, "receiver", 8)))) {
                defs.modifiers.back() =
                    static_cast<std::uint16_t>(defs.modifiers.back() | modifier::receiver);
            }
            defs.receiver.push_back(ts_node_is_null(d.receiver)
                                        ? StrRef{}
                                        : intern(parse::node_text(d.receiver, source_)));
            if (f.language == "rust") {
                defs.block.push_back(
                    rust_item_block(d.node, parent == kNone ? TSNode{} : rows.def_nodes[parent]));
            }
            if (f.language == "java") {
                defs.static_parameters.push_back(
                    d.kind == DefKind::method && (head.modifiers & modifier::static_) != 0
                        ? intern(java_static_parameters(d.node, source_))
                        : StrRef{});
            }
        };
        const auto first = static_cast<std::uint32_t>(defs.size());
        if (unnamed[i]) {
            // nothing: see `unnamed`
        } else if (d.member) {
            emit(d.qualifier_more);
            if (first != defs.size() && parent != around) {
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
        rows.emitted_count.push_back(std::max(1U, static_cast<std::uint32_t>(defs.size()) - first));
        rows.emitted.push_back(d.member ? around : first == defs.size() ? parent : first);
    }
}

} // namespace ulsp::analysis::extract::detail
