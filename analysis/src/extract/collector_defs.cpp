// The definition rows of a file: one per name, in document order, each with its
// owner and qualified name.
#include "analysis/parse/ts_handles.hpp"
#include "collector.hpp"
#include "collector_nodes.hpp"
#include "def_attributes.hpp"
#include "interner.hpp"
#include "java_parameters.hpp"
#include "ruby_functions.hpp"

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
            k.csharp_record_candidate = k.csharp_record_candidate || d.csharp_record_candidate;
            if (k.doc.empty()) {
                k.doc = d.doc;
            }
            if (ts_node_is_null(k.qualifier)) {
                k.qualifier = d.qualifier;
                k.qualifier_more = d.qualifier_more;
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

void Collector::add_defs(FileFacts& f, Interner& intern, Rows& rows) const {
    auto& defs = f.defs;
    std::pmr::vector<std::uint32_t> stack(scratch_);
    std::pmr::unordered_map<std::uint64_t, std::uint32_t> ordinals(scratch_);
    std::pmr::unordered_set<std::uint64_t> members(scratch_);
    std::pmr::unordered_set<std::uint32_t> module_functions(scratch_); // Ruby: where each starts
    // Index the friend nodes and their two immediate descendant levels in one
    // cursor walk per tree. ts_node_parent scans wide sibling lists from the
    // start, making a parent lookup for each recovered definition quadratic.
    std::pmr::unordered_multimap<std::uint64_t, TSNode> cpp_friends(scratch_);
    if (f.language == "cpp") {
        std::pmr::unordered_set<const TSTree*> trees(scratch_);
        for (const auto* d : rows.kept) {
            if (!trees.insert(d->node.tree).second) {
                continue;
            }
            parse::TreeCursor cursor(ts_tree_root_node(d->node.tree));
            std::uint32_t depth = 0;
            std::pmr::vector<std::uint32_t> friends(scratch_);
            for (;;) {
                const auto node = cursor.node();
                if (std::string_view(ts_node_type(node)) == "friend_declaration") {
                    friends.push_back(depth);
                }
                if (!friends.empty() && depth - friends.back() < 3) {
                    cpp_friends.emplace(span_key(node), node);
                }
                if (ts_tree_cursor_goto_first_child(cursor.get())) {
                    ++depth;
                    continue;
                }
                for (;;) {
                    if (!friends.empty() && friends.back() == depth) {
                        friends.pop_back();
                    }
                    if (ts_tree_cursor_goto_next_sibling(cursor.get())) {
                        break;
                    }
                    if (!ts_tree_cursor_goto_parent(cursor.get())) {
                        goto next_tree;
                    }
                    --depth;
                }
            }
        next_tree:;
        }
    }
    // Per `kept`: its name was too long to give, or it is inside one whose was.
    std::pmr::vector<bool> unnamed(rows.kept.size(), false, scratch_);
    const auto key_of = [](StrRef qualified, DefKind kind) {
        return (std::uint64_t{qualified.offset} << 8U) | static_cast<std::uint8_t>(kind);
    };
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
        std::string q(parent != kNone && !d.absolute ? f.str(defs.qualified_name[parent])
                                                     : std::string_view{});
        if (d.prefix) {
            std::string outer(parse::node_text(d.qualifier, source_));
            if (!q.empty()) {
                outer += d.rules->qualifier;
                outer += q;
            }
            q = std::move(outer);
        } else if (!ts_node_is_null(d.qualifier)) {
            if (!q.empty()) {
                q += d.rules->qualifier;
            }
            q += parse::node_text(d.qualifier, source_);
        }
        auto head = head_attributes(d.node, d.name, source_, *d.rules);
        if (f.language == "cpp") {
            const auto [first, last] = cpp_friends.equal_range(span_key(d.node));
            for (auto it = first; it != last; ++it) {
                if (ts_node_eq(it->second, d.node)) {
                    head.modifiers = static_cast<std::uint16_t>(head.modifiers | kCppFriend);
                    break;
                }
            }
        }
        if (d.csharp_record_candidate) {
            head.modifiers =
                static_cast<std::uint16_t>(head.modifiers | kCsharpRecordPropertyCandidate);
        }
        if (f.language == "csharp" &&
            (std::string_view(ts_node_type(d.node)) == "property_declaration" ||
             (std::string_view(ts_node_type(d.node)) == "parameter" && d.kind == DefKind::field))) {
            head.modifiers = static_cast<std::uint16_t>(head.modifiers | kCsharpProperty);
        }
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
            const auto key = key_of(qualified, d.kind);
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
            defs.visibility.push_back(head.visibility);
            defs.modifiers.push_back(head.modifiers);
            defs.parent.push_back(parent);
            defs.ordinal.push_back(ordinals[key]++);
            if ((f.language == "csharp" && (head.modifiers & kCsharpProperty) != 0) ||
                (f.language == "cpp" && name_text.starts_with("operator"))) {
                const auto type = ts_node_child_by_field_name(d.node, "type", 4);
                if (ts_node_is_null(type)) {
                    defs.type.emplace_back();
                } else {
                    defs.type.push_back(intern(parse::node_text(type, source_)));
                }
            } else {
                defs.type.emplace_back(); // Tier 3 fills it (types/annotate)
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
            for (std::uint32_t child = 0; child < ts_node_named_child_count(d.qualifier_more);
                 ++child) {
                const auto target = ts_node_named_child(d.qualifier_more, child);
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
