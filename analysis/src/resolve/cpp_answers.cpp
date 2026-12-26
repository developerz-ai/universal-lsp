// The C++ answers one function body shares. A name used ten times in a function
// means one thing ten times, unless something between two uses declares it or
// changes the scopes; the first lookup then serves them all.
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "lookup.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using extract::Span;

bool Lookup::cpp_unheard(Sid name) const {
    return ws_.names.by_name(name).empty() && ws_.cpp_names.by_name(name).empty();
}

Workspace::CppCalled Lookup::cpp_called(Sid name) const {
    const auto [at, first] = ws_.cpp_called.try_emplace(name);
    auto& out = at->second;
    if (first) {
        const auto more = ws_.cpp_names.by_name(name); // aliases of namespaces come first
        out.other = !more.empty() && more.back().kind != CppName::Kind::alias;
        for (const auto& e : ws_.names.by_name(name)) {
            ws_.candidates_examined.step();
            if (e.family == self_.family) {
                (e.kind == DefKind::module ? out.space : out.other) = true;
            }
            if (out.space && out.other) {
                break;
            }
        }
    }
    return out;
}

bool CppLookup::names_space(Sid name) const {
    return std::ranges::any_of(ws_.cpp_names.by_name(name, CppName::Kind::alias),
                               [&](const CppName& e) { return in_unit(e.file); });
}

bool CppLookup::leads_to(std::string_view path, SymRef target, Site site) {
    const auto scopes = resolve_path(path, from(site));
    return !scopes.uncertain && scopes.found.size() == 1 && !scopes.found.front().type.empty() &&
           scopes.found.front().type.front() == target;
}

bool Lookup::cpp_leads(std::uint32_t ref, SymRef target) {
    const auto& refs = facts_.refs;
    const auto name = facts_.str(refs.name[ref]);
    const auto sid = consult(name);
    if (!cpp_called(sid).space && !cpp().names_space(sid)) {
        return true;
    }
    const auto path = cpp_join(facts_.str(refs.receiver[ref]), name);
    return cpp().leads_to(path, target, {.offset = at_, .enclosing = refs.enclosing[ref]});
}

/// A function whose body has no `using`, alias, `#if` or include: the scopes a
/// name is looked up in are the same from its name to its end.
bool Lookup::cpp_plain(std::uint32_t function) {
    const auto& defs = facts_.defs;
    if (function == extract::kNone || !extract::callable(defs.kind[function])) {
        return false;
    }
    const Span body{defs.name_range[function].bytes.end, defs.range[function].bytes.end};
    const auto in = [&](std::uint32_t at) { return body.begin <= at && at <= body.end; };
    if (!in(at_)) {
        return false;
    }
    const auto [plain, first] = cpp_kept_.plain.try_emplace(function, true);
    if (first) {
        const auto cuts = [&](Span s) { return in(s.begin) || in(s.end); };
        plain->second = std::ranges::none_of(facts_.cpp->usings.statement, cuts) &&
                        std::ranges::none_of(facts_.namespace_aliases->statement, cuts) &&
                        std::ranges::none_of(facts_.namespace_directives->statement, cuts) &&
                        std::ranges::none_of(facts_.cpp->conditionals, cuts) &&
                        std::ranges::none_of(facts_.imports.range, cuts, &extract::Range::bytes);
    }
    return plain->second;
}

/// Nothing in the body of `function` declares `name`, hides it or makes it a macro.
bool Lookup::cpp_undeclared_in(std::uint32_t function, Sid name) const {
    const auto& defs = facts_.defs;
    const Span body{defs.name_range[function].bytes.end, defs.range[function].bytes.end};
    const auto in = [&](std::uint32_t at) { return body.begin <= at && at <= body.end; };
    return std::ranges::none_of(self_.by_name.find(name), in,
                                [&](std::uint32_t row) { return defs.range[row].bytes.begin; }) &&
           std::ranges::none_of(ws_.cpp_names.by_name(name, CppName::Kind::hidden, file_), in,
                                [&](const CppName& e) {
                                    ++ws_.candidates_examined;
                                    return facts_.cpp->hidden.at[e.row];
                                }) &&
           std::ranges::none_of(ws_.cpp_names.by_name(name, CppName::Kind::macro, file_), in,
                                [&](const CppName& e) { return facts_.cpp->macro_at[e.row]; });
}

Outcome Lookup::cpp_bare(std::string_view text, RefContext context, std::uint32_t enclosing,
                         std::uint32_t call) {
    const auto name = consult(text);
    if (cpp_unheard(name)) {
        return Outcome::park();
    }
    // The arguments of a call bring in their own namespaces: one of a type nobody knows, any.
    const auto& cpp = *facts_.cpp;
    const auto typed = std::ranges::equal_range(cpp.argument_call, call);
    const bool unknown =
        typed.size() == 1 && facts_.str(cpp.argument_type[static_cast<std::size_t>(
                                 typed.begin() - cpp.argument_call.begin())]) == "?";
    if ((!typed.empty() && !unknown) || !cpp_plain(enclosing) ||
        !cpp_undeclared_in(enclosing, name)) {
        return cpp_find_bare(text, context, enclosing, call);
    }
    const CppKept::Question question{name, enclosing, context, passed_.value_or(extract::kAnyArity),
                                     unknown};
    if (const auto known = cpp_kept_.answers.find(question); known != cpp_kept_.answers.end()) {
        return known->second;
    }
    auto o = cpp_find_bare(text, context, enclosing, call);
    cpp_kept_.answers.emplace(question, o);
    return o;
}

} // namespace ulsp::analysis::resolve
