// A bare name in a type or a namespace: what the ones around it declare, from the inside out.
#include "closed_sets.hpp"
#include "counted_calls.hpp"
#include "lookup.hpp"
#include "python_scopes.hpp"
#include "records.hpp"
#include "ruby_lookup.hpp"

#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

bool Lookup::bare_reaches_members(std::uint32_t cls, std::uint32_t enclosing) {
    if (!self_.implicit_self) {
        // Python: in the class body itself (`double = unit * 2`), never in a method.
        return self_.language == "python" && visible_from(cls, enclosing) &&
               !python_class_skipped(facts_.defs, enclosing,
                                     [cls](std::uint32_t p) { return p == cls; });
    }
    // A Ruby class does not see the methods of the one around it.
    return self_.language != "ruby" || owner_of(enclosing) == SymRef{file_, cls};
}

Outcome Lookup::nested(std::string_view text, RefContext context, std::uint32_t enclosing) {
    const auto& defs = facts_.defs;
    for (auto scope = enclosing; scope != extract::kNone; scope = defs.parent[scope]) {
        if (!extract::owns_members(defs.kind[scope]) ||
            (self_.language == "php" && context == RefContext::read &&
             defs.kind[scope] != DefKind::module) ||
            (self_.language == "python" &&
             python_class_skipped(defs, enclosing, [&](std::uint32_t p) { return p == scope; }))) {
            continue; // a method does not see its class body's names bare
        }
        std::string q(facts_.str(defs.qualified_name[scope]));
        q += defs.kind[scope] == DefKind::module ? self_.module_sep : self_.sep;
        q += text;
        const auto qsid = ws_.strings.find(q);
        if (!qsid) {
            continue;
        }
        const bool own = bare_reaches_members(scope, enclosing);
        std::vector<SymRef> found;
        for (const auto& e : ws_.names.by_qname(*qsid)) {
            ++ws_.candidates_examined;
            if (e.family == self_.family && reachable(e) && accepts(context, e.kind) &&
                !constructor_unmeant(rec(e.ref.file), e.ref.def, context) && same_language(e) &&
                same_package(e.ref) && (own || !is_member(rec(e.ref.file).surface(), e.ref.def))) {
                found.push_back(e.ref);
            }
        }
        if (self_.language == "ruby") {
            ruby().prefer_home(q, found);
        }
        if (context == RefContext::call) {
            move_miscounted(ws_, found, passed_, miscounted_);
        }
        if (auto o = Outcome::of(std::move(found), Provenance::resolved);
            o.kind != Outcome::Kind::none) {
            ClosedSets(*this).of_places(o);
            return o;
        }
    }
    return {};
}

} // namespace ulsp::analysis::resolve
