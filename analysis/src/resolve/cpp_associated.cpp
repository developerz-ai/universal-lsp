// Argument-dependent lookup (C++ [basic.lookup.argdep]): a call by a bare name also finds the
// functions of the namespaces its arguments' types are of.
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <charconv>
#include <system_error>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;

namespace {

/// How many arguments `type` gives the template `path`, a part of it: 1 of `Box` in
/// `Pair<Box<A>, B>`.
std::uint32_t arguments_given(std::string_view type, std::string_view path) {
    auto at = static_cast<std::size_t>(path.data() - type.data()) + path.size();
    if (at + 1 >= type.size() || type[at] != '<' || type[at + 1] == '>') {
        return 0;
    }
    std::uint32_t out = 1;
    int depth = 0;
    for (; at < type.size(); ++at) {
        const char c = type[at];
        depth += c == '<' || c == '(' ? 1 : c == '>' || c == ')' ? -1 : 0;
        if (depth == 0) {
            break;
        }
        out += c == ',' && depth == 1 ? 1U : 0U;
    }
    return out;
}

} // namespace

void CppLookup::associated(CppFound& found, std::uint32_t call, std::string_view name,
                           const From& at) {
    const auto function = [&](SymRef t) {
        return extract::callable(rec(t.file).surface().defs.kind[t.def]);
    };
    if (found.hidden ||
        (found.any() && !(found.in_namespace && std::ranges::all_of(found.targets, function)))) {
        return; // a member, a local or a non-function: no argument-dependent lookup
    }
    const auto& cpp = *lookup_.facts_.cpp;
    const auto rows = std::ranges::equal_range(cpp.argument_call, call);
    Associated of;
    for (auto row = rows.begin(); row != rows.end(); ++row) {
        const auto type = lookup_.facts_.str(
            cpp.argument_type[static_cast<std::size_t>(row - cpp.argument_call.begin())]);
        if (type == "?") {
            of.unknown = of.open = true;
        } else {
            associate(type, at, of);
        }
    }
    CppFound added;
    for (const auto& space : of.spaces) {
        merge(added, declared(space, name, RefContext::call, at));
    }
    if (of.open || (of.unknown && !found.any() && added.targets.empty())) {
        const auto others = free_functions(name, at); // one of them may be the argument's
        found.uncertain = found.uncertain || !others;
        for (const auto t : others.value_or(std::vector<SymRef>{})) {
            if (std::ranges::find(added.targets, t) == added.targets.end()) {
                added.targets.push_back(t);
            }
        }
    }
    // Another file's declaration of this file's definition is no second function.
    std::erase_if(added.targets, [&](SymRef t) {
        return !function(t) || std::ranges::any_of(found.targets, [&](SymRef f) {
            return f == t ||
                   (f.file == root_ && t.file != root_ && same_function(f, t).value_or(false));
        });
    });
    added.hidden = false;
    if (!added.targets.empty()) {
        added.uncertain = added.uncertain || of.unknown || !unit_->tu.complete();
        add_definitions(added);
        merge(found, std::move(added));
    }
}

void CppLookup::associate(std::string_view type, const From& at, Associated& out) {
    for (const auto path : cpp_names_in(type)) { // `std::vector<app::X>` has two
        if (path.starts_with("std::") && standard(at)) {
            continue;
        }
        bool known = false;
        for (const auto& scope : resolve_path(path, at).found) {
            if (scope.type.empty()) {
                continue;
            }
            const auto cls = scope.type.front();
            if (rec(cls.file).surface().defs.kind[cls.def] == DefKind::type) {
                const auto of = spelled(cls, at); // an alias is no type of its own
                if (of && out.read.emplace(cls.file, cls.def, 0).second) {
                    associate(of->type, of->at, out);
                }
                known = of.has_value();
                continue;
            }
            known = true;
            associate_class(cls, 0, out);
            associate_defaults(cls, arguments_given(type, path), at, out);
        }
        if (!known) {
            out.unknown = true;
            out.open = out.open || !lookup_.cpp_unheard(lookup_.consult(cpp_last(path)));
        }
    }
}

void CppLookup::associate_defaults(SymRef cls, std::uint32_t given, const From& at,
                                   Associated& out) {
    const auto& facts = rec(cls.file).surface();
    const auto name = ws_.strings.find("<" + std::string(facts.str(facts.defs.name[cls.def])));
    const auto owner = ws_.strings.find(cpp_parent(facts.str(facts.defs.qualified_name[cls.def])));
    if (!name || !owner || !out.read.emplace(cls.file, cls.def, given).second) {
        return;
    }
    // `template <class V = N::T> struct Box;` may say it, where the class itself does not.
    for (const auto& e : ws_.cpp_names.by_name(*name, CppName::Kind::alias)) {
        const auto from = e.owner == *owner && in_unit(e.file) ? read_from(e, at) : std::nullopt;
        if (!from) {
            continue;
        }
        const auto& said = rec(e.file).surface();
        const auto target = said.str(said.namespace_aliases->target[e.row]);
        std::uint32_t index = 0;
        const auto* const end = target.data() + target.size();
        const auto number = std::from_chars(target.data(), end, index);
        if (number.ec == std::errc{} && number.ptr != end && index >= given) {
            associate({number.ptr + 1, end}, *from, out);
        }
    }
}

/// The namespaces a class associates: its own and its bases'.
void CppLookup::associate_class(SymRef type, int depth, Associated& out) {
    constexpr int max_bases = 4;
    if (!out.asked.emplace(type.file, type.def, depth).second) {
        return;
    }
    const auto& record = rec(type.file);
    const auto& facts = record.surface();
    auto owner = facts.defs.parent[type.def];
    while (owner != extract::kNone && facts.defs.kind[owner] != DefKind::module) {
        owner = facts.defs.parent[owner];
    }
    std::string space(owner == extract::kNone ? std::string_view{}
                                              : facts.str(facts.defs.qualified_name[owner]));
    // An inline namespace is looked up with the one around it.
    for (auto around = unit_->inlined.find(std::string(cpp_parent(space)));
         !space.empty() && around != unit_->inlined.end() &&
         std::ranges::find(around->second, space) != around->second.end();
         around = unit_->inlined.find(std::string(cpp_parent(space)))) {
        space = around->first;
    }
    if (std::ranges::find(out.spaces, space) == out.spaces.end()) {
        out.spaces.push_back(std::move(space));
    }
    Lookup there(ws_, type.file, facts, lookup_.consulted_, lookup_.stems_);
    for (const auto r : record.bases.find(type.def)) {
        const auto base = depth < max_bases ? there.proven_base(r) : std::nullopt;
        if (base && *base != type) {
            associate_class(*base, depth + 1, out);
        } else {
            out.unknown = true;
        }
    }
}

std::optional<std::vector<SymRef>> CppLookup::free_functions(std::string_view name,
                                                             const From& at) const {
    std::vector<SymRef> out;
    const auto all = ws_.names.by_name(ws_.strings.intern(name));
    if (all.size() > std::size_t{4} * kCandidateCap) {
        return std::nullopt;
    }
    for (const auto& e : all) {
        ++ws_.candidates_examined;
        const auto& facts = rec(e.ref.file).surface();
        const auto& defs = facts.defs;
        const bool free = resolve::in_namespace(facts, e.ref.def) ||
                          (defs.parent[e.ref.def] == extract::kNone &&
                           facts.str(defs.qualified_name[e.ref.def]) == name);
        if (e.family == rec(root_).family && extract::callable(e.kind) && free &&
            lookup_.takes_arguments(e.ref) &&
            shown(e.ref.file, defs.name_range[e.ref.def].bytes.end, at)) {
            out.push_back(e.ref);
        }
    }
    return out;
}

} // namespace ulsp::analysis::resolve
