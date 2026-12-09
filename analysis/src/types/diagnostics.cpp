// Type diagnostics, only when certain (plan 101 slice 20): a call with an
// argument count its declaration cannot take, and a member a closed class
// and all its bases lack. A receiver whose type is not proven, a class with
// a base from another file, an overload, a decorated member: no diagnostic.
#include "generator.hpp"

#include <algorithm>

namespace ulsp::analysis::types::detail {
namespace {

bool closed(const Solver& solver, const Checks& checks, Sym klass, int depth) {
    const auto* info = solver.find_class(klass);
    if (info == nullptr || info->table != kNoId || checks.open_classes.contains(klass) ||
        depth > kMaxBaseDepth) {
        return false; // from another file, a Lua table, open, or too deep to know
    }
    return std::ranges::all_of(info->bases,
                               [&](Sym base) { return closed(solver, checks, base, depth + 1); });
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
    out = checks.found;
    auto& store = solver.store();
    const std::vector<std::uint32_t> no_reads;
    for (const auto& call : checks.method_calls) {
        const auto receiver = solver.subject(solver.zonk(call.receiver));
        const auto& t = store.term(receiver);
        if (t.kind != TermKind::nominal && t.kind != TermKind::statics) {
            continue;
        }
        const bool is_static = t.kind == TermKind::statics;
        const auto owner = solver.member_owner(t.name, call.member, is_static);
        if (owner == kNoId) {
            continue;
        }
        const auto it = checks.methods.find(method_key(owner, is_static, call.member));
        if (it == checks.methods.end() || !it->second.known ||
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
        if (t.kind != TermKind::nominal || !closed(solver, checks, t.name, 0) ||
            std::ranges::find(rules.object_members, member) != rules.object_members.end()) {
            continue;
        }
        out.push_back({.span = c.why.span,
                       .code = "type.member",
                       .message = "`" + std::string(store.name(t.name)) + "` has no member `" +
                                  std::string(member) + "`"});
    }
    std::ranges::sort(out, {}, [](const TypeDiagnostic& d) {
        return std::tuple{d.span.begin, d.span.end, d.code};
    });
}

} // namespace ulsp::analysis::types::detail
