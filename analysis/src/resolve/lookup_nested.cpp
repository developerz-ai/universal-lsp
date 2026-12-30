// A bare name by the scopes around it, from the inside out: what the file declares, and what the
// types and namespaces it stands in do, wherever they are written.
#include "closed_sets.hpp"
#include "counted_calls.hpp"
#include "imports.hpp"
#include "lookup.hpp"
#include "overloads.hpp"
#include "python_name.hpp"
#include "python_scopes.hpp"
#include "quoted_programs.hpp"
#include "records.hpp"
#include "ruby_lookup.hpp"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

namespace {

/// What a name is in the scope nearest to a use of it.
struct Nearest {
    std::optional<Nearness> scope;
    std::vector<SymRef> found;

    void add(Nearness in, SymRef def) {
        if (scope > in) {
            return;
        }
        if (scope != in) {
            found.clear();
            scope = in;
        }
        found.push_back(def);
    }
};

} // namespace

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

Outcome Lookup::local(Sid name, RefContext context, std::uint32_t enclosing) {
    const auto program = facts_.quoted_at(at_);
    const auto rows = program != extract::kNone    ? self_.quoted->find(name)
                      : self_.language == "python" ? python_rows(ws_, file_, name, context)
                                                   : self_.by_name.find(name);
    if (rows.empty()) {
        return {};
    }
    const auto& defs = facts_.defs;
    const bool value = self_.unseen_names == extract::UnseenNames::es_module && of_value(context);
    Nearest nearest;
    Nearest values;
    for (const auto d : rows) {
        ws_.candidates_examined.step(); // each as deep as the file nests
        const auto kind = defs.kind[d];
        const auto parent = defs.parent[d];
        if (!accepts(context, kind, reading_) || constructor_unmeant(self_, d, context) ||
            !same_language(SymRef{file_, d}) ||
            facts_.quoted_at(defs.name_range[d].bytes.begin) != program) {
            continue;
        }
        if (is_member(facts_, d) &&
            (parent == extract::kNone || !bare_reaches_members(parent, enclosing))) {
            continue;
        }
        if (self_.language == "php" && context == RefContext::read && in_class(facts_, d)) {
            continue; // `TOP` is a constant of the namespace; a class's is `self::TOP`
        }
        if (!visible_from(scope_in(facts_, seen_in(facts_, d), program), enclosing) ||
            (self_.language == "csharp" &&
             detail::csharp_outside_namespace(facts_, d, enclosing)) ||
            (self_.language == "python" &&
             python_class_skipped(defs, enclosing, [&](std::uint32_t p) { return p == parent; }))) {
            continue;
        }
        if (const auto seen = nearness(facts_, d, place(enclosing))) {
            nearest.add(*seen, {file_, d});
            if (value && extract::names_value(kind)) {
                values.add(*seen, {file_, d});
            }
        }
    }
    // A scope with an `interface Till {}` alone hides no class from `new Till()`.
    auto best = std::move(values.scope && values.scope != nearest.scope ? values : nearest).found;
    if (context == RefContext::call) {
        move_miscounted(ws_, best, passed_, miscounted_);
        if (auto refused = Overloads(*this).set_aside(best); !refused.empty()) {
            best = std::move(refused); // chain() goes on from them
        }
    }
    auto o = Outcome::of(std::move(best), Provenance::resolved);
    ClosedSets(*this).of_scope(o, enclosing);
    return o;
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
            if (e.family == self_.family && reachable(e) && accepts(context, e.kind, reading_) &&
                !constructor_unmeant(rec(e.ref.file), e.ref.def, context) && same_language(e) &&
                same_package(e.ref) && (own || !is_member(rec(e.ref.file).surface(), e.ref.def)) &&
                nearness(rec(e.ref.file).surface(), e.ref.def,
                         e.ref.file == file_ ? place(enclosing) : extract::kNone)) {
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
