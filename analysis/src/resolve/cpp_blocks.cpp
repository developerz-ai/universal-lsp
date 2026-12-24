// What the blocks of a C or C++ function bind a name to: its variables, its using
// statements, the types and functions declared in it. The innermost one that has the
// name hides it further out, and ends with its `}`.
#include "../extract/cpp_local_scope.hpp"
#include "cpp_lookup.hpp"
#include "lookup.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::CppScope;
using extract::RefContext;
using extract::Span;

namespace {

bool holds(Span span, std::uint32_t at) {
    return span.begin <= at && at < span.end;
}

/// The outermost function, or variable with a lambda in it, around `at`: every block
/// around `at` is in it. Empty outside of all.
Span body_around(const extract::FileFacts& facts, std::uint32_t at) {
    Span out;
    for (auto d = at == extract::kNone ? at : extract::definition_at(facts, at);
         d != extract::kNone; d = facts.defs.parent[d]) {
        if (extract::callable(facts.defs.kind[d]) || extract::holds_value(facts.defs.kind[d])) {
            out = facts.defs.range[d].bytes;
        }
    }
    return out;
}

} // namespace

std::vector<CppLookup::Local> CppLookup::local_definitions(Sid name, const From& at,
                                                           std::uint32_t begin,
                                                           std::uint32_t end) const {
    const auto& record = rec(root_);
    const auto& facts = record.surface();
    std::vector<Local> out;
    const auto body = body_around(facts, at.offset);
    const auto rows = record.by_name.find(name); // in document order
    for (auto next = std::ranges::lower_bound(
             rows, body.begin, {},
             [&](std::uint32_t row) { return facts.defs.range[row].bytes.begin; });
         !body.empty() && next != rows.end(); ++next) {
        const auto row = *next;
        if (facts.defs.range[row].bytes.begin > at.offset) {
            break;
        }
        ++ws_.candidates_examined;
        if (facts.defs.name_range[row].bytes.end > at.offset) {
            continue;
        }
        const auto scope = extract::cpp_local_scope(facts, row);
        if (holds(scope, at.offset) && scope.begin >= begin && scope.begin < end &&
            !excluded(root_, facts.defs.range[row].bytes.begin, at)) {
            out.push_back({.opens = scope.begin, .def = row});
        }
    }
    std::ranges::stable_sort(out, std::ranges::greater{}, &Local::opens);
    return out;
}

CppFound CppLookup::variable_level(Sid name, const From& at, std::uint32_t begin) const {
    const auto& hidden = rec(root_).surface().cpp->hidden;
    CppFound out;
    for (const auto& e : ws_.cpp_names.by_name(name, CppName::Kind::hidden, root_)) {
        ++ws_.candidates_examined;
        const auto declared_at = hidden.at[e.row];
        if (scope_kind(e) == CppScope::block && declared_at <= at.offset &&
            holds(hidden.scope[e.row], at.offset) && hidden.scope[e.row].begin >= begin &&
            !excluded(root_, declared_at, at)) {
            out.hidden = true;
            out.conditional = out.conditional && in_conditional(root_, declared_at, at);
        }
    }
    return out;
}

/// What the block scopes of the root file opening in [begin, end) bind `name`
/// to at `at`: the innermost one that binds it at all.
CppFound CppLookup::block_level(std::string_view name, RefContext context, const From& at,
                                std::uint32_t begin, std::uint32_t end) {
    const auto& facts = ws_.records[root_].surface();
    const auto inside = [&](Span scope) {
        return holds(scope, at.offset) && scope.begin >= begin && scope.begin < end;
    };
    const auto sid = ws_.strings.intern(name);

    struct Binding {
        std::uint32_t opens; // its scope
        CppName entry;
        std::uint32_t def; // else a definition's row
    };

    std::vector<Binding> bindings;
    for (const auto& e : ws_.cpp_names.by_name(sid, CppName::Kind::hidden, root_)) {
        ++ws_.candidates_examined;
        const auto declared_at = facts.cpp->hidden.at[e.row];
        const auto scope = facts.cpp->hidden.scope[e.row];
        if (scope_kind(e) == CppScope::block && declared_at <= at.offset && inside(scope) &&
            !excluded(root_, declared_at, at) && !lookup_.cpp_alias_row(e)) {
            bindings.push_back({scope.begin, e, extract::kNone});
        }
    }
    for (const auto& e : ws_.cpp_names.by_name(sid, CppName::Kind::using_name, root_)) {
        const auto scope = facts.cpp->usings.scope[e.row];
        if (scope_kind(e) == CppScope::block &&
            facts.cpp->usings.statement[e.row].end <= at.offset && inside(scope)) {
            bindings.push_back({scope.begin, e, extract::kNone});
        }
    }
    const auto& defs = facts.defs;
    for (const auto& [opens, def] : local_definitions(sid, at, begin, end)) {
        // An enumerator is what its enum's statement below says.
        if (!extract::names_type(defs.kind[defs.parent[def]]) &&
            cpp_accepts(context, defs.kind[def])) {
            bindings.push_back({opens, {}, def});
        }
    }
    std::ranges::stable_sort(bindings, std::ranges::greater{}, &Binding::opens);
    CppFound out;
    auto scope = begin;
    for (const auto& [opens, entry, def] : bindings) {
        if (out.any() && !out.conditional && opens < scope) {
            break;
        }
        scope = opens;
        CppFound found;
        if (def != extract::kNone) {
            add_target(found, {root_, def}, at);
        } else if (entry.kind == CppName::Kind::hidden) {
            found.hidden = true;
            found.conditional = in_conditional(root_, facts.cpp->hidden.at[entry.row], at);
        } else {
            found = introduced(entry, name, context, at);
        }
        merge(out, std::move(found));
    }
    // `using enum` binds the enumerators it has, not every name: it counts
    // only where it is further in than what bound the name above.
    auto best = out.any() ? scope + 1 : begin;
    CppFound by_enum;
    const auto& usings = facts.cpp->usings;
    for (std::uint32_t row = 0; row < usings.size(); ++row) {
        if (usings.enumerators[row] == 0 || usings.scope_kind[row] != CppScope::block ||
            usings.statement[row].end > at.offset || !inside(usings.scope[row]) ||
            usings.scope[row].begin < best) {
            continue;
        }
        auto found = enumerators(sid, context, at,
                                 [&](const CppName& e) { return e.file == root_ && e.row == row; });
        if (found.any()) {
            if (usings.scope[row].begin > best && !found.conditional) {
                by_enum = {};
            }
            best = found.conditional ? best : usings.scope[row].begin;
            merge(by_enum, std::move(found));
        }
    }
    if (!by_enum.any() || by_enum.conditional) {
        merge(by_enum, std::move(out)); // an `#if` may skip the statement
    }
    return by_enum;
}

} // namespace ulsp::analysis::resolve
