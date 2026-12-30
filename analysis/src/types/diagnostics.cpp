// Type diagnostics, only when certain (plan 101 slice 20): a call with an
// argument count its declaration cannot take, and a member a closed class
// and all its bases lack. A receiver whose type is not proven, a class with
// a base from another file, an overload, a decorated member: no diagnostic.
#include "generator.hpp"

#include <algorithm>
#include <tuple>

namespace ulsp::analysis::types::detail {
namespace {

/// Closedness by (class, depth): a diamond's shared base is decided once.
using Closed = FlatMap<std::uint64_t, bool>;

bool closed(const Solver& solver, const Checks& checks, Sym klass, int depth, Closed& memo) {
    const auto key = (std::uint64_t{klass} << 8U) | static_cast<std::uint64_t>(depth);
    if (const auto it = memo.find(key); it != memo.end()) {
        return it->second;
    }
    const auto* info = solver.find_class(klass);
    bool out = info != nullptr && info->table == kNoId && !checks.open_classes.contains(klass) &&
               depth <= kMaxBaseDepth; // not from another file, a Lua table, open, too deep
    for (std::size_t i = 0; out && i < info->bases.size(); ++i) {
        out = closed(solver, checks, info->bases[i], depth + 1, memo);
    }
    memo.emplace(key, out);
    return out;
}

std::string plural(std::uint32_t n) {
    return std::to_string(n) + (n == 1 ? " argument" : " arguments");
}

} // namespace

std::string arity_message(std::string_view name, const Arity& arity, std::uint32_t argc) {
    const auto takes = arity.min == arity.max
                           ? plural(arity.min)
                           : std::to_string(arity.min) + " to " + plural(arity.max);
    return "`" + std::string(name) + "` takes " + takes + ", " + std::to_string(argc) + " given";
}

void check(const Checks& checks, Solver& solver, const TypeRules& rules,
           std::vector<TypeDiagnostic>& out) {
    out.clear();
    for (const auto& call : checks.function_calls) {
        const auto& arity = checks.functions[call.function];
        if (arity.known && (call.argc < arity.min || call.argc > arity.max)) {
            out.push_back({.span = call.span,
                           .code = "type.arity",
                           .message = arity_message(call.name, arity, call.argc)});
        }
    }
    auto& store = solver.store();
    // A member something assigns (`c.run = g`) may hold another callable:
    // its declaration's count is not the call's.
    FlatSet<std::uint64_t> written;
    for (const auto& c : solver.log()) {
        if (c.kind != ConstraintKind::member_write) {
            continue;
        }
        const auto& t = store.term(solver.subject(solver.zonk(c.a)));
        if (t.kind == TermKind::nominal || t.kind == TermKind::statics) {
            written.insert(method_key(solver.real(t.name), t.kind == TermKind::statics, c.member));
        }
    }
    const std::vector<std::uint32_t> no_reads;
    Closed memo;
    for (const auto& call : checks.method_calls) {
        const auto receiver = solver.subject(solver.zonk(call.receiver));
        const auto& t = store.term(receiver);
        if (t.kind != TermKind::nominal && t.kind != TermKind::statics) {
            continue;
        }
        const bool is_static = t.kind == TermKind::statics;
        const auto klass = solver.real(t.name);
        const auto owner = solver.member_owner(klass, call.member, is_static);
        if (owner == kNoId) {
            continue;
        }
        const auto it = checks.methods.find(method_key(owner, is_static, call.member));
        if (it == checks.methods.end() || !it->second.known ||
            written.contains(method_key(klass, is_static, call.member)) ||
            written.contains(it->first) ||
            (call.argc >= it->second.min && call.argc <= it->second.max)) {
            continue;
        }
        out.push_back({.span = call.span,
                       .code = "type.arity",
                       .message = arity_message(store.name(call.member), it->second, call.argc)});
    }
    for (const auto index : rules.closed_classes ? solver.undecided() : no_reads) {
        const auto& c = solver.log()[index];
        if (c.kind != ConstraintKind::member_read) {
            continue;
        }
        const auto receiver = solver.subject(solver.zonk(c.a));
        const auto& t = store.term(receiver);
        const auto member = store.name(c.member);
        const auto klass = solver.real(t.name);
        if (t.kind != TermKind::nominal || !closed(solver, checks, klass, 0, memo) ||
            std::ranges::find(rules.object_members, member) != rules.object_members.end()) {
            continue;
        }
        out.push_back({.span = c.why.span,
                       .code = "type.member",
                       .message = "`" + std::string(store.name(klass)) + "` has no member `" +
                                  std::string(member) + "`"});
    }
    std::ranges::sort(out, {}, [](const TypeDiagnostic& d) {
        return std::tuple{d.span.begin, d.span.end, d.code};
    });
}

} // namespace ulsp::analysis::types::detail
