// Literals: a primitive's row by its spelling, object literals and tables.
#include "generator.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <optional>

namespace ulsp::analysis::types::detail {
namespace {

/// The number an integer literal spells (`0x1F`, `1_000`, `2u`), or nullopt
/// when it is more than 64 bits hold, or no integer.
std::optional<std::uint64_t> integer(std::string_view spelled) {
    unsigned base = 10;
    if (spelled.size() > 2 && spelled[0] == '0' && (spelled[1] == 'x' || spelled[1] == 'X')) {
        base = 16;
        spelled.remove_prefix(2);
    } else if (spelled.size() > 2 && spelled[0] == '0' &&
               (spelled[1] == 'b' || spelled[1] == 'B')) {
        base = 2;
        spelled.remove_prefix(2);
    }
    std::uint64_t out = 0;
    bool digits = false;
    for (const char c : spelled) {
        const auto lower = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        unsigned digit = base;
        if (c >= '0' && c <= '9') {
            digit = static_cast<unsigned>(c - '0');
        } else if (base == 16 && lower >= 'a' && lower <= 'f') {
            digit = static_cast<unsigned>(lower - 'a' + 10);
        } else if (c == '_') {
            continue;
        } else if (digits && (lower == 'u' || lower == 'l')) {
            break; // the suffix
        }
        if (digit >= base) {
            return std::nullopt;
        }
        if (out > (UINT64_MAX - digit) / base) {
            return std::nullopt; // past 64 bits: past every row's bound
        }
        out = out * base + digit;
        digits = true;
    }
    return digits ? std::optional(out) : std::nullopt;
}

} // namespace

std::string_view Generator::literal(TSNode n) const {
    // `b'x'`: the prefix before the quote picks the row (Python bytes); a
    // row listing no prefixes is the default.
    const auto spelled = text(n);
    std::string prefix(spelled.substr(0, std::min(spelled.find_first_of("'\"`"), spelled.size())));
    std::ranges::transform(prefix, prefix.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const NodeRule* fallback = nullptr;
    // `value`: the greatest number the row's type holds; one past it takes a
    // later row (C# `2147483648` is a uint, Kotlin's a Long).
    const auto number = integer(spelled);
    const auto holds = [&](const NodeRule& r) {
        if (r.value.empty()) {
            return true;
        }
        const auto most = integer(r.value);
        return number.has_value() && most.has_value() && *number <= *most;
    };
    for (const auto* r : index_.all_rows(ts_node_type(n))) {
        if (r->role != Role::literal || !holds(*r)) {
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
    if (script()) {
        expected_.written_as(n, r, depth);
    }
    for (const auto c : named(n)) {
        const std::string_view type = ts_node_type(c);
        if (type == r.field) {
            const auto key = field(c, r.key);
            const auto written = field(c, r.value);
            const auto* vr = script() ? rule(written) : nullptr;
            TermId result = kNoId;
            const auto value = vr != nullptr && vr->role == Role::function
                                   ? function(written, *vr, kNoId, depth + 1, &result)
                                   : expr(written, depth + 1);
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
            if (result != kNoId) { // `find: () => new Row()`: what a call of it gives
                site(key, SiteKind::def_type, result);
            }
        } else if (type == r.shorthand) {
            labels.push_back(store_.intern(text(c)));
            auto* b = lookup(text(c));
            types.push_back(b == nullptr ? store_.unknown() : b->read());
            hand_on(types.back());
        } else { // a spread or a method: the shape is not all known
            closed = false;
            const auto* mr = script() ? rule(c) : nullptr;
            if (mr == nullptr || mr->role != Role::function) {
                (void)expr(c, depth + 1);
                continue;
            }
            TermId result = kNoId;
            (void)function(c, *mr, kNoId, depth + 1, &result);
            site(field(c, mr->name), SiteKind::def_type, result);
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
