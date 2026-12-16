// Literals: a primitive's row by its spelling, object literals and tables.
#include "generator.hpp"

#include <algorithm>
#include <cctype>

namespace ulsp::analysis::types::detail {

std::string_view Generator::literal(TSNode n) const {
    // `b'x'`: the prefix before the quote picks the row (Python bytes); a
    // row listing no prefixes is the default.
    const auto spelled = text(n);
    std::string prefix(spelled.substr(0, std::min(spelled.find_first_of("'\"`"), spelled.size())));
    std::ranges::transform(prefix, prefix.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const NodeRule* fallback = nullptr;
    for (const auto* r : by_node_.find(std::string_view(ts_node_type(n)))->second) {
        if (r->role != Role::literal) {
            continue;
        }
        // `1j`: a suffix (any case) picks the row too (Python complex).
        if (!r->modifier.empty()) {
            const auto lower = [](unsigned char c) { return std::tolower(c); };
            if (spelled.size() >= r->modifier.size() &&
                std::ranges::equal(spelled.substr(spelled.size() - r->modifier.size()), r->modifier,
                                   {}, lower, lower)) {
                return r->type;
            }
            continue;
        }
        if (r->operators.empty()) {
            fallback = fallback == nullptr ? r : fallback;
        } else if (std::ranges::find(r->operators, prefix) != r->operators.end()) {
            return r->type;
        }
    }
    return fallback == nullptr ? std::string_view{} : std::string_view(fallback->type);
}

TermId Generator::record(TSNode n, const NodeRule& r, int depth) {
    std::vector<Sym> labels;
    std::vector<TermId> types;
    bool closed = true;
    for (const auto c : named(n)) {
        const std::string_view type = ts_node_type(c);
        if (type == r.field) {
            const auto key = field(c, r.key);
            const auto value = expr(field(c, r.value), depth + 1);
            const auto* kr = rule(key);
            if (ts_node_is_null(key) ||
                (kr != nullptr && kr->role != Role::identifier && kr->role != Role::literal)) {
                closed = false; // a computed key
                continue;
            }
            auto label = text(key);
            const bool quoted = label.size() >= 2 &&
                                (label.front() == '"' || label.front() == '\'') &&
                                label.back() == label.front();
            if (quoted) {
                label = label.substr(1, label.size() - 2); // "quoted": the content
            }
            labels.push_back(store_.intern(label));
            types.push_back(value);
            site(key, SiteKind::member, value);
        } else if (type == r.shorthand) {
            labels.push_back(store_.intern(text(c)));
            auto* b = lookup(text(c));
            types.push_back(b == nullptr ? store_.unknown() : b->type);
        } else {
            (void)expr(c, depth + 1); // a spread or a method: the shape is not all known
            closed = false;
        }
    }
    return closed ? store_.record(labels, types) : store_.unknown();
}

TermId Generator::table(TSNode n, const NodeRule& r, int depth) {
    const auto t = solver_.new_table();
    for (const auto c : named(n)) {
        if (std::string_view(ts_node_type(c)) != r.field) {
            (void)expr(c, depth + 1);
            continue;
        }
        const auto key = field(c, r.key);
        const auto value = expr(field(c, r.value), depth + 1);
        const auto* kr = rule(key);
        if (ts_node_is_null(key) || kr == nullptr || kr->role != Role::identifier) {
            continue; // positional or computed: not a named field
        }
        solver_.add({.kind = ConstraintKind::member_write,
                     .a = t,
                     .b = value,
                     .member = store_.intern(text(key)),
                     .first = 0,
                     .count = 0,
                     .why = why(c, "table")});
        site(key, SiteKind::member, value);
    }
    return t;
}

} // namespace ulsp::analysis::types::detail
