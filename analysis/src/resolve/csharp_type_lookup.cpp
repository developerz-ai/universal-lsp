#include "analysis/extract/csharp_type_identity.hpp"
#include "analysis/extract/type_hints.hpp"
#include "imports.hpp"
#include "lookup.hpp"
#include "quoted_programs.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::kNone;
using extract::RefContext;
using graph::Provenance;

std::string_view identity(const extract::FileFacts& facts, std::uint32_t def) {
    return facts.defs.csharp_identity.empty() ? std::string_view{}
                                              : facts.str(facts.defs.csharp_identity[def]);
}

Outcome incomplete() {
    Outcome out;
    out.kind = Outcome::Kind::over_cap;
    return out;
}

} // namespace

bool Lookup::csharp_same_owner(SymRef owner, SymRef member) {
    const auto& there = rec(member.file).surface();
    const auto p = there.defs.parent[member.def];
    return p != kNone &&
           (SymRef{member.file, p} == owner || detail::parts_of_one(ws_, owner, {member.file, p}));
}

Outcome Lookup::csharp_candidate_members(const TypeIn& in, std::string_view name,
                                         RefContext context) {
    const auto here = std::exchange(at_, in.at);
    const auto owners = types_named(in.type, in.enclosing);
    const auto written =
        in.type.find('.') == std::string_view::npos
            ? Outcome{}
            : types_named(std::string("global::") + std::string(in.type), in.enclosing);
    at_ = here;
    if (owners.kind != Outcome::Kind::candidates && !written.found()) {
        return Outcome::park();
    }
    const OfSide of(side_, in.itself ? MemberSide::statics : MemberSide::instances);
    std::vector<SymRef> found;
    for (const auto owner : written.found() ? written.targets : owners.targets) {
        auto members = member_of(owner, name, context, 0);
        found.insert(found.end(), members.begin(), members.end());
    }
    auto out = Outcome::of(std::move(found), Provenance::heuristic);
    out.demote(); // An exact member match cannot settle an uncertain receiver.
    return out.found() ? out : Outcome::park();
}

std::string_view Lookup::csharp_receiver_identity(std::uint32_t ref) const {
    const auto& ids = facts_.refs.csharp_identity;
    return self_.language == "csharp" && !ids.empty() ? facts_.str(ids[ref]) : std::string_view{};
}

Outcome Lookup::csharp_read_name(std::string_view name, std::uint32_t enclosing, Outcome value) {
    const auto nominal = [&](SymRef target) {
        return target.def != kNone &&
               extract::names_type(rec(target.file).surface().defs.kind[target.def]);
    };
    if (value.found() && std::ranges::none_of(value.targets, nominal)) {
        return value;
    }
    if (value.found() && !std::ranges::all_of(value.targets, nominal)) {
        std::erase_if(value.targets, nominal);
        auto others = Outcome::of(std::move(value.targets), Provenance::heuristic);
        others.demote();
        return others;
    }
    return csharp_written_type(name, RefContext::type, enclosing);
}

Outcome Lookup::csharp_static_member(std::string_view key, std::string_view name,
                                     RefContext context, std::uint32_t enclosing) {
    consult(name);
    const auto type = csharp_type_lookup(key, RefContext::type, enclosing);
    if (type.found()) {
        std::vector<SymRef> found;
        for (const auto owner : type.targets) {
            auto members = member_of(owner, name, context, 0, true);
            found.insert(found.end(), members.begin(), members.end());
        }
        auto out = Outcome::of(std::move(found), type.alone);
        if (!type.certain()) {
            out.demote();
        }
        return out.found() ? out : Outcome::park();
    }
    if (type.kind != Outcome::Kind::none || key.starts_with("global::")) {
        return Outcome::park();
    }
    // A dotted name of zero-arity segments might also be a namespace or value path.
    for (auto part = key; !part.empty();) {
        const auto dot = part.find('.');
        if (!part.substr(0, dot).ends_with("`0")) {
            return Outcome::park();
        }
        part.remove_prefix(dot == std::string_view::npos ? part.size() : dot + 1);
    }
    return {};
}

bool Lookup::csharp_type_context(RefContext context) {
    return context == RefContext::type || context == RefContext::inherit ||
           context == RefContext::instantiate;
}

Outcome Lookup::csharp_written_type(std::string_view name, RefContext context,
                                    std::uint32_t enclosing) {
    return csharp_type_lookup(extract::csharp_written(extract::untagged(name)), context, enclosing);
}

Outcome Lookup::csharp_type_reference(std::uint32_t ref) {
    const auto& refs = facts_.refs;
    const auto name = facts_.str(refs.name[ref]);
    consult(name);
    if (facts_.str(refs.receiver[ref]) == "?csharp-namespace") {
        // A using recovered inside a top-level block names a namespace, not a type.
        const auto key = csharp_receiver_identity(ref);
        const auto path = extract::csharp_unqualified(key);
        if (path.find('.') == std::string::npos || extract::csharp_written(path) != key) {
            return Outcome::park();
        }
        const auto exact = consult(path);
        std::vector<SymRef> found;
        for (const auto& entry : ws_.names.by_qname(exact)) {
            ws_.candidates_examined.step();
            if (entry.family == self_.family && entry.kind == extract::DefKind::module) {
                found.push_back(entry.ref);
            }
        }
        return found.empty() ? Outcome::park()
                             : Outcome::of(std::move(found), Provenance::resolved);
    }
    const auto enclosing = scope_of(facts_, ref);
    if (parameter_bound(name, refs.context[ref], enclosing)) {
        return Outcome::park();
    }
    auto out = csharp_type_lookup(csharp_receiver_identity(ref), refs.context[ref], enclosing);
    if (out.kind == Outcome::Kind::candidates && !out.in_doubt &&
        out.alone == Provenance::resolved) {
        const auto first = out.targets.front();
        out.closed = std::ranges::all_of(out.targets, [&](SymRef other) {
            return first == other || detail::parts_of_one(ws_, first, other);
        });
    }
    return out;
}

Outcome Lookup::csharp_type_lookup(std::string_view key, RefContext context,
                                   std::uint32_t enclosing) {
    if (key.empty()) {
        return Outcome::park();
    }
    const bool rooted = key.starts_with("global::");
    if (rooted) {
        key.remove_prefix(8);
    }
    const auto leaf = extract::csharp_leaf(key);
    const auto name = consult(leaf.substr(0, leaf.find('`')));
    // Adding or removing an owner can change an answer even if the nested
    // name itself is still present elsewhere.
    for (auto owners = key.substr(0, key.size() - leaf.size()); !owners.empty();) {
        const auto dot = owners.find('.');
        const auto segment = owners.substr(0, dot);
        consult(segment.substr(0, segment.find('`')));
        owners.remove_prefix(dot + 1);
    }
    const auto& defs = facts_.defs;
    const auto heir = context == RefContext::inherit && enclosing != kNone &&
                              extract::names_type(defs.kind[enclosing])
                          ? std::optional(SymRef{file_, enclosing})
                          : std::nullopt;
    const auto is_heir = [&](SymRef type) {
        return heir && (type == *heir || detail::parts_of_one(ws_, *heir, type));
    };
    const auto around =
        context == RefContext::inherit && enclosing != kNone ? defs.parent[enclosing] : enclosing;
    const auto direct = [&](SymRef owner, bool inherited, std::vector<SymRef>& found) {
        const auto owner_key = identity(rec(owner.file).surface(), owner.def);
        if (owner_key.empty()) {
            return;
        }
        const auto request = std::string(owner_key) + '.' + std::string(key);
        const auto exact = ws_.strings.find(extract::csharp_unqualified(request));
        if (!exact) {
            return;
        }
        for (const auto& e : ws_.names.by_qname(*exact)) {
            ws_.candidates_examined.step();
            if (e.family != self_.family || !extract::names_type(e.kind) ||
                !accepts(context, e.kind) || !reachable(e) || is_heir(e.ref)) {
                continue;
            }
            const auto& there = rec(e.ref.file).surface();
            const auto v = there.defs.visibility[e.ref.def];
            if (inherited &&
                (v == extract::Visibility::private_ || v == extract::Visibility::unspecified)) {
                continue;
            }
            if (extract::csharp_matches(identity(there, e.ref.def), request) &&
                csharp_same_owner(owner, e.ref)) {
                found.push_back(e.ref);
            }
        }
    };
    if (!rooted) {
        std::optional<bool> nested_exists;
        for (auto scope = around; scope != kNone; scope = defs.parent[scope]) {
            if (!extract::names_type(defs.kind[scope])) {
                continue;
            }
            std::vector<SymRef> found;
            direct({file_, scope}, false, found);
            if (!found.empty()) {
                return Outcome::of(std::move(found), Provenance::resolved);
            }
            if (rec(file_).bases.find(scope).empty()) {
                continue;
            }
            if (!nested_exists) {
                nested_exists =
                    std::ranges::any_of(ws_.names.by_name(name), [&](const NameEntry& e) {
                        ws_.candidates_examined.step();
                        if (e.family != self_.family || !extract::names_type(e.kind) ||
                            !accepts(context, e.kind)) {
                            return false;
                        }
                        const auto& f = rec(e.ref.file).surface();
                        return extract::in_class(f, e.ref.def) &&
                               extract::csharp_leaf(identity(f, e.ref.def)) == leaf;
                    });
            }
            if (!*nested_exists) {
                continue;
            }
            std::vector<SymRef> path;
            bool uncertain = false;
            constexpr std::size_t kMaxBases = 32;
            std::size_t read = 0;
            // A declaration hides ancestors on its own branch, not on a competing branch.
            const auto search = [&](const auto& walk, SymRef owner) -> bool {
                if (std::ranges::find(path, owner) != path.end()) {
                    uncertain = true;
                    return true;
                }
                if (!path.empty()) {
                    const auto before = found.size();
                    direct(owner, true, found);
                    if (found.size() != before) {
                        return true;
                    }
                }
                path.push_back(owner);
                const auto& record = rec(owner.file);
                Lookup there(ws_, owner.file, record.surface(), consulted_, stems_);
                for (const auto row : record.bases.find(owner.def)) {
                    if (++read > kMaxBases) {
                        return false;
                    }
                    const auto base = there.proven_base(row);
                    if (!base || base->def == kNone) {
                        uncertain = true;
                    } else if (!walk(walk, *base)) {
                        return false;
                    }
                }
                path.pop_back();
                return true;
            };
            if (!search(search, {file_, scope})) {
                return incomplete();
            }
            if (!found.empty()) {
                auto out = Outcome::of(std::move(found), Provenance::resolved);
                if (uncertain || out.kind == Outcome::Kind::candidates) {
                    out.demote();
                }
                return out;
            }
            if (uncertain) {
                return Outcome::park();
            }
        }
        const auto first = key.substr(0, key.find('.'));
        if (first.ends_with("`0")) {
            const auto bound = first.substr(0, first.size() - 2);
            const auto alias_name = consult(bound);
            if (!self_.imports_by_name.find(alias_name).empty()) {
                auto alias = imported(alias_name, bound, RefContext::type, around);
                if (key == first && alias.kind != Outcome::Kind::none) {
                    return std::ranges::any_of(alias.targets, is_heir) ? Outcome::park() : alias;
                }
                if (alias.kind != Outcome::Kind::none) {
                    std::vector<SymRef> nested;
                    const auto suffix = key.substr(first.size() + 1);
                    if (alias.kind == Outcome::Kind::external) {
                        std::vector<std::uint32_t> rows;
                        const auto imports = imports_in_view(alias_name, around, rows);
                        if (imports.size() == 1) {
                            const auto space = detail::resolve_csharp_namespace(
                                ws_, self_, imports.front(), &consulted_);
                            if (!space.external) {
                                const auto path =
                                    "global::" + space.original + '.' + std::string(suffix);
                                auto result = detail::csharp_visible_type(
                                    ws_, file_, path, context, around, std::nullopt, heir);
                                return result.kind == Outcome::Kind::none ? Outcome::park()
                                                                          : result;
                            }
                        }
                    }
                    for (const auto owner : alias.targets) {
                        const auto owner_key = identity(rec(owner.file).surface(), owner.def);
                        if (owner_key.empty()) {
                            continue;
                        }
                        const auto exact = std::string("global::") + std::string(owner_key) + '.' +
                                           std::string(suffix);
                        auto result = detail::csharp_visible_type(ws_, file_, exact, context,
                                                                  around, std::nullopt, heir);
                        std::erase_if(result.targets, [&](SymRef member) {
                            return !csharp_same_owner(owner, member);
                        });
                        nested.insert(nested.end(), result.targets.begin(), result.targets.end());
                        if (!result.certain()) {
                            alias.demote();
                        }
                    }
                    auto result = Outcome::of(std::move(nested), alias.provenance);
                    if (!alias.certain()) {
                        result.demote();
                    }
                    return result.found() ? result : Outcome::park();
                }
            }
        }
    }
    const auto query = rooted ? std::string("global::") + std::string(key) : std::string(key);
    auto visible =
        detail::csharp_visible_type(ws_, file_, query, context, around, std::nullopt, heir);
    if (visible.kind != Outcome::Kind::none || rooted || leaf != key) {
        return visible;
    }
    auto project = csharp_project_type(name, context, around, leaf);
    return std::ranges::any_of(project.targets, is_heir) ? Outcome::park() : project;
}

} // namespace ulsp::analysis::resolve
