// A C or C++ name with nothing in front of it: a macro, else what the scopes
// around it have, else what the rest of the workspace has under the name.
#include "cpp_lookup.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

namespace {

bool reads_or_writes(RefContext context) {
    return context == RefContext::read || context == RefContext::write;
}

/// `scoped`, what the scopes say, where one of `macros` may be in effect.
Outcome weigh(Outcome scoped, CppMacros macros, bool complete) {
    if (macros.targets.empty()) {
        return scoped;
    }
    const bool nothing = scoped.kind == Outcome::Kind::none;
    if (!nothing && !macros.expands) {
        return scoped; // `min` where only `min(a, b)` is a macro
    }
    auto targets = std::move(macros.targets);
    targets.insert(targets.end(), scoped.targets.begin(), scoped.targets.end());
    // The name means something: with nothing else called that, the macro.
    auto out = Outcome::of(std::move(targets), Provenance::resolved);
    if (!nothing || !complete || macros.unread) {
        out.demote();
    }
    return out;
}

} // namespace

Outcome Lookup::cpp_find_bare(std::string_view text, RefContext context, std::uint32_t enclosing,
                              std::uint32_t call) {
    auto macros = cpp().macros(consult(text), context, {.offset = at_, .enclosing = enclosing});
    if (macros.decided) {
        return Outcome::of(std::move(macros.targets), Provenance::resolved);
    }
    if (context == RefContext::macro) {
        // `#ifdef X` ahead of any `#define X` it reads: another file's, which the
        // build may have. The default an `#ifndef X` gives is no use of itself.
        auto o = Outcome::of(std::move(macros.targets), Provenance::resolved);
        if (macros.unread) {
            o.demote();
        }
        return o.kind == Outcome::Kind::none ? cpp_macros_elsewhere(text) : o;
    }
    return cpp_or_elsewhere(weigh(cpp_in_scope(text, context, enclosing, call), std::move(macros),
                                  cpp().unit().complete()),
                            text, context, enclosing);
}

Outcome Lookup::cpp_or_elsewhere(Outcome in_scope, std::string_view text, RefContext context,
                                 std::uint32_t enclosing) {
    if (in_scope.kind == Outcome::Kind::none) {
        return cpp_out_of_sight(text, context, enclosing);
    }
    return in_scope;
}

Outcome Lookup::cpp_macros_elsewhere(std::string_view text) const {
    std::vector<SymRef> found;
    for (const auto& e : ws_.cpp_names.by_name(ws_.strings.intern(text), CppName::Kind::macro)) {
        ++ws_.candidates_examined;
        const auto def = rec(e.file).surface().cpp->macro_def[e.row];
        if (e.file != file_ && def != extract::kNone) {
            found.push_back({e.file, def});
        }
    }
    auto o = Outcome::of(std::move(found), Provenance::heuristic);
    o.demote();
    return o.kind == Outcome::Kind::none ? Outcome::park() : o;
}

Outcome Lookup::cpp_in_scope(std::string_view text, RefContext context, std::uint32_t enclosing,
                             std::uint32_t call) {
    const CppLookup::Site site{.offset = at_, .enclosing = enclosing};
    // `Grid<kWidth>`, `(kWidth) * 2`: a value where the grammar reads a type.
    const bool type = context == RefContext::type;
    if (self_.language == "c") {
        auto o = cpp().c_name(text, context, site);
        return type && o.kind == Outcome::Kind::none ? cpp().c_name(text, RefContext::read, site)
                                                     : o;
    }
    auto found = cpp().unqualified(text, context, site, call);
    if (type && !found.any()) {
        found = cpp().unqualified(text, RefContext::read, site);
    }
    return cpp().outcome(std::move(found), context);
}

Outcome Lookup::cpp_out_of_sight(std::string_view text, RefContext context,
                                 std::uint32_t enclosing) {
    if (reads_or_writes(context) && self_.language == "cpp") {
        // A variable no file has: never a same-named enumerator elsewhere.
        return cpp_macros_elsewhere(text);
    }
    if (self_.language == "c") {
        // C before 1999 let a function be called undeclared, and the linker finds it by its
        // name; a header that is not here may declare another one of that name. Whatever else
        // a C file uses, it has read: what is not here came from a header or a macro nobody
        // indexed.
        const auto name = consult(text);
        auto o = global(name, context, false, false, enclosing);
        if (o.certain() &&
            (context != RefContext::call ||
             rec(o.targets.front().file).surface().defs.kind[o.targets.front().def] !=
                 DefKind::function ||
             cpp().may_be_a_librarys(name))) {
            o.demote();
        }
        if (o.found() || o.kind == Outcome::Kind::over_cap) {
            return o;
        }
        if (auto copies = cpp().in_absent_headers(name); !copies.empty()) {
            o = Outcome::of(std::move(copies), Provenance::heuristic);
            o.demote();
            return o;
        }
        return cpp_macros_elsewhere(text);
    }
    // Whoever the name alone suggests, and never for certain unless it is this
    // file's own.
    auto o = chain(text, context, enclosing);
    const auto specialization = [&](SymRef t) {
        const auto& facts = rec(t.file).surface();
        return extract::names_type(facts.defs.kind[t.def]) &&
               facts.str(facts.defs.qualified_name[t.def]).ends_with('>');
    };
    if (o.found() && std::ranges::any_of(o.targets, specialization)) {
        // `Conv<T>` where the template itself has no body: one of those written out for a `T`,
        // whichever file it is in.
        o = global(consult(text), context, false, false, enclosing);
        o.demote();
    }
    o.demote_if([&](SymRef t) { return t.file != file_ || cpp().excluded(t, at_); });
    return o;
}

Outcome Lookup::cpp_macro_body(std::uint32_t ref) {
    const auto& refs = facts_.refs;
    const auto text = facts_.str(refs.name[ref]);
    const auto receiver = facts_.str(refs.receiver[ref]);
    const auto context = refs.context[ref];
    at_ = extract::kNone; // whatever the unit has shown by the time it is used
    if (receiver == "?") {
        return global(consult(text), context, true);
    }
    if (refs.receiver_is_path[ref] != 0 && self_.language == "c") {
        return cpp().c_tag(text, {});
    }
    if (refs.receiver_is_path[ref] != 0) {
        return cpp_path(receiver, text, context, extract::kNone);
    }
    const auto macro = refs.enclosing[ref];
    const auto around = facts_.defs.parent[macro];
    // `#define free(p) free(p)`: in what it makes, a macro's own name is no macro.
    auto o = text == facts_.str(facts_.defs.name[macro])
                 ? cpp_or_elsewhere(cpp_in_scope(text, context, around, extract::kNone), text,
                                    context, around)
                 : cpp_find_bare(text, context, around, extract::kNone);
    // A local variable where the macro is used comes first, and in C++ every scope there. And
    // a build that has the macro has nothing of another branch of the `#if` around it.
    o.demote_if([&](SymRef t) {
        const auto kind = rec(t.file).surface().defs.kind[t.def];
        const bool anywhere =
            kind == DefKind::macro || (self_.language == "c" && kind != DefKind::variable);
        return !anywhere || cpp().excluded(t, refs.range[ref].bytes.begin);
    });
    return o;
}

} // namespace ulsp::analysis::resolve
