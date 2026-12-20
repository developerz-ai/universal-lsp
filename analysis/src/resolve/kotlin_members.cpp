// A Kotlin member reached through a path of nested types (`Outer.Inner.f`), the
// extensions a class's member table holds, and the extensions a value may mean
// instead of a member or a standard function.
#include "lookup.hpp"

#include <algorithm>
#include <optional>
#include <span>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

namespace {

bool class_like(DefKind kind) {
    return kind == DefKind::class_ || kind == DefKind::interface || kind == DefKind::type ||
           kind == DefKind::module;
}

} // namespace

Outcome Lookup::kotlin_qualified_member(std::string_view type, std::string_view member,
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
            if (class_like(target.surface().defs.kind[row]) && target.declares_import(type, row)) {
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
    // One conservative rule, whatever the extension's file, visibility or imports: it
    // may be meant unless its receiver is proven another class than the value's.
    const auto* extensions = ws_.names.extensions(consult(name));
    if (extensions == nullptr) {
        return false;
    }
    // The value's own hierarchy, by name (as spelled, and as the classes are called):
    // a library type's is its name alone. A base not proven may be any receiver.
    constexpr std::size_t kMost = 16; // a hierarchy, not a cycle in broken source
    std::vector<std::string_view> hierarchy{type.substr(type.rfind('.') + 1), "Any"};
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
            if (rec(e.file).family != self_.family) {
                continue;
            }
            any = true;
            if (out == nullptr) {
                return true;
            }
            if (std::ranges::find(*out, e) != out->end()) {
                continue; // of the class's member table already (kotlin_receiver_members)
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

std::optional<std::vector<SymRef>>
Lookup::kotlin_receiver_members(SymRef owner, std::string_view name, RefContext context) {
    const auto* extensions = ws_.names.extensions(consult(name));
    if (extensions == nullptr) {
        return std::vector<SymRef>{};
    }
    const auto it = extensions->by_receiver.find(rec(owner.file).def_name[owner.def]);
    if (it == extensions->by_receiver.end()) {
        return std::vector<SymRef>{};
    }
    // Each is proven by a lookup in its own file: past the cap, too many to tell.
    if (it->second.size() > kCandidateCap) {
        return std::nullopt;
    }
    std::vector<SymRef> found;
    for (const auto e : it->second) {
        ++ws_.candidates_examined;
        const auto& r = rec(e.file);
        const auto& defs = r.surface().defs;
        // A private top-level one is its file's, and a lookup may stand in another file
        // than the call it answers (a callee's type, walked where it is declared): left
        // to the candidates.
        if (r.family != self_.family || !accepts(context, defs.kind[e.def]) ||
            defs.visibility[e.def] == extract::Visibility::private_) {
            continue;
        }
        Lookup there(ws_, e.file, r.surface(), consulted_, stems_);
        if (there.kotlin_receiver(e.def) == owner) {
            found.push_back(e);
        }
    }
    return found;
}

std::optional<SymRef> Lookup::kotlin_receiver(std::uint32_t def) {
    // `fun Store.shout()`: Store as this file names it (an import, an alias, its
    // package), never a class elsewhere that is called the same.
    const auto q = facts_.str(facts_.defs.qualified_name[def]);
    auto p = Provenance::resolved;
    const auto receiver = type_named(q.substr(0, q.rfind('.')), extract::kNone, p);
    return p == Provenance::resolved ? receiver : std::nullopt;
}

} // namespace ulsp::analysis::resolve
