// A Kotlin member reached through a path of nested types (`Outer.Inner.f`),
// the extensions a value may mean instead of a member or a standard function, and what of
// another file is seen at all.
#include "analysis/resolve/jvm_source_roots.hpp"
#include "kotlin_lookup.hpp"
#include "lookup.hpp"
#include "overloads.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <span>

namespace ulsp::analysis::resolve {

using extract::RefContext;
using graph::Provenance;

bool kotlin_sees(Workspace& ws, FileId from, SymRef ref) {
    if (ref.file == from || ref.def == extract::kNone) {
        return true;
    }
    const auto& there = ws.records[ref.file];
    if (there.language == "kotlin") {
        const auto& defs = there.surface().defs;
        auto top = ref.def;
        while (defs.parent[top] != extract::kNone) {
            top = defs.parent[top];
        }
        if (defs.visibility[top] == extract::Visibility::private_) {
            return false;
        }
    }
    const auto platforms = [&](FileId file) {
        const auto [known, fresh] = ws.platforms.try_emplace(file);
        if (fresh) {
            known->second = platforms_of(ws.files.path(file));
        }
        return known->second;
    };
    return sees_platforms(platforms(from), platforms(ref.file));
}

bool kept_in_module(Workspace& ws, FileId from, SymRef ref) {
    return ref.def != extract::kNone &&
           ws.records[ref.file].surface().defs.visibility[ref.def] ==
               extract::Visibility::internal &&
           other_module(ws.files.path(from), ws.files.path(ref.file));
}

Outcome Lookup::nested_type_member(std::string_view type, std::string_view member,
                                   RefContext context, std::uint32_t enclosing) {
    const auto first_dot = type.find('.');
    const auto first = type.substr(0, first_dot);
    const auto lexical = by_name(first, RefContext::type, enclosing);
    if (lexical.certain() && lexical.provenance == Provenance::resolved) {
        auto owner = lexical.targets.front();
        for (auto rest = type.substr(first_dot + 1); !rest.empty();) {
            const auto dot = rest.find('.');
            const auto nested = member_of(owner, rest.substr(0, dot), RefContext::type, 0);
            if (nested.size() != 1) {
                Outcome parked;
                parked.kind = Outcome::Kind::parked;
                return parked;
            }
            owner = nested.front();
            if (dot == std::string_view::npos) {
                break;
            }
            rest.remove_prefix(dot + 1);
        }
        auto result = Outcome::of(member_of(owner, member, context, 0), Provenance::heuristic);
        if (result.kind == Outcome::Kind::none) {
            result.kind = Outcome::Kind::parked;
        }
        return result;
    }
    return {};
}

Outcome Lookup::kotlin_qualified_member(std::string_view type, std::string_view member,
                                        RefContext context, std::uint32_t enclosing) {
    if (auto o = nested_type_member(type, member, context, enclosing);
        o.kind != Outcome::Kind::none) {
        return o;
    }
    // Use the same source-root search and declaration check as Kotlin imports.
    // A qualified annotation cannot be satisfied by the bound short name.
    const auto resolution = resolve_import(
        {.language = self_.language, .importer = ws_.files.path(file_), .spec = type, .bound = {}},
        ws_);
    for (auto& stem : import_stems(type)) {
        stems_.push_back(std::move(stem));
    }
    const auto leaf = consult(type.substr(type.rfind('.') + 1));
    std::vector<SymRef> owners;
    for (const auto file : resolution.targets) {
        const auto& target = rec(file);
        for (const auto row : target.by_name.find(leaf)) {
            ++ws_.candidates_examined;
            if (extract::owns_members(target.surface().defs.kind[row]) &&
                target.declares_import(type, row)) {
                owners.push_back({file, row});
            }
        }
    }
    std::vector<SymRef> members;
    if (owners.size() == 1) {
        members = member_of(owners.front(), member, context, 0);
    }
    auto result = Outcome::of(std::move(members), Provenance::heuristic);
    if (result.kind == Outcome::Kind::none) {
        result.kind = Outcome::Kind::parked;
    }
    return result;
}

bool Lookup::kotlin_extensions(std::string_view type, std::uint32_t enclosing,
                               std::string_view name, std::vector<SymRef>* out) {
    // One conservative rule, whatever the extension's file or imports: it may be meant
    // unless the caller never sees it, or its receiver is proven another class than the
    // value's.
    const auto* extensions = ws_.names.extensions(self_.family, consult(name), ws_.records);
    if (extensions == nullptr) {
        return false;
    }
    // The value's own hierarchy, by name (as spelled, and as the classes are called):
    // a library type's is its name alone. A base not proven may be any receiver.
    constexpr std::size_t kMost = 16; // a hierarchy, not a cycle in broken source
    const auto spelled = extract::untagged(type);
    std::vector<std::string_view> hierarchy{spelled.substr(spelled.rfind('.') + 1), "Any"};
    bool open = false;
    auto p = Provenance::resolved;
    if (const auto cls = type_named(type, enclosing, p); cls && p == Provenance::resolved) {
        std::vector<SymRef> all{*cls};
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& o = rec(all[i].file);
            hierarchy.push_back(o.surface().str(o.surface().defs.name[all[i].def]));
            Lookup there(ws_, all[i].file, o.surface(), consulted_, stems_);
            for (const auto r : o.bases.find(all[i].def)) {
                const auto base = all.size() < kMost ? there.proven_base(r) : std::nullopt;
                open = open || !base;
                if (base && std::ranges::find(all, *base) == all.end()) {
                    all.push_back(*base);
                }
            }
        }
    }
    bool any = false;
    const std::size_t full = out == nullptr ? 0 : out->size() + kCandidateCap + 1;
    // True when done: asked only whether (the first answers), or past the cap.
    const auto take = [&](std::span<const SymRef> bucket) {
        for (const auto e : bucket) {
            ++ws_.candidates_examined;
            if (rec(e.file).family != self_.family || !kotlin_sees(ws_, ws_.speaker, e) ||
                Overloads(*this).takes(e) == Tri::no) {
                continue;
            }
            any = true;
            if (out == nullptr) {
                return true;
            }
            if (std::ranges::find(*out, e) != out->end()) {
                continue; // of the class's member table already (receiver_members)
            }
            out->push_back(e);
            if (out->size() >= full) {
                return true;
            }
        }
        return false;
    };
    // Only the buckets of receivers the value may be: none scanned in vain.
    if (take(extensions->any)) {
        return any;
    }
    if (open) {
        for (const auto& [receiver, bucket] : extensions->by_receiver) {
            if (take(bucket)) {
                return any;
            }
        }
        return any;
    }
    std::ranges::sort(hierarchy);
    hierarchy.erase(std::ranges::unique(hierarchy).begin(), hierarchy.end());
    for (const auto receiver : hierarchy) {
        const auto sid = ws_.strings.find(receiver);
        const auto it = sid ? extensions->by_receiver.find(*sid) : extensions->by_receiver.end();
        if (it != extensions->by_receiver.end() && take(it->second)) {
            return any;
        }
    }
    return any;
}

} // namespace ulsp::analysis::resolve
