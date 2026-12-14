// Ruby methods. A bare call is a call on self: the class around it answers,
// with its ancestors, never the class that one is written in. In a module,
// self is whatever includes the module.
#include "lookup.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

bool Lookup::ruby_includers(SymRef module, std::vector<SymRef>& includers) {
    const auto& record = rec(module.file);
    const auto name = consult(record.surface().str(record.surface().defs.name[module.def]));
    const auto uses = ws_.names.included(name);
    if (uses.size() > kCandidateCap) {
        return false; // included everywhere: no answer worth its cost
    }
    bool every = true;
    for (const auto& use : uses) {
        const auto& there = rec(use.file);
        if (there.family != self_.family) {
            continue;
        }
        Lookup in(ws_, use.file, there.surface(), consulted_, stems_);
        if (in.proven_base(use.def) != module) {
            continue;
        }
        if (there.surface().refs.enclosing[use.def] == extract::kNone) {
            every = false; // `Class.new { include M }`: what its self has is not known
        } else {
            includers.push_back({use.file, there.surface().refs.enclosing[use.def]});
        }
    }
    return every;
}

bool Lookup::ruby_on_self(SymRef owner, std::string_view name, RefContext context, int depth,
                          std::vector<SymRef>& found) {
    constexpr int kMaxDepth = 4; // modules included in modules
    const auto own = member_of(owner, name, context, 0);
    found.insert(found.end(), own.begin(), own.end());
    const auto is_module = [&](SymRef def) {
        return rec(def.file).surface().defs.kind[def.def] == DefKind::module;
    };
    if (!is_module(owner) || depth == kMaxDepth || found.size() > kCandidateCap) {
        return !own.empty(); // else an ancestor that is not here, or method_missing
    }
    std::vector<SymRef> includers;
    bool every = ruby_includers(owner, includers);
    for (const auto includer : includers) {
        if (own.empty() || is_module(includer)) {
            every = ruby_on_self(includer, name, context, depth + 1, found) && every;
            continue;
        }
        // The module answers, unless the class has one of its own.
        const auto over = direct_members(includer, name, context, false);
        found.insert(found.end(), over.begin(), over.end());
    }
    return every && (!own.empty() || !includers.empty());
}

Outcome Lookup::ruby_self_call(SymRef owner, std::string_view name, RefContext context) {
    consult(name);
    std::vector<SymRef> found;
    const bool every = ruby_on_self(owner, name, context, 0, found);
    std::ranges::sort(found, {}, [](SymRef r) { return std::pair(r.file, r.def); });
    const auto same = std::ranges::unique(found);
    found.erase(same.begin(), same.end());
    auto o = Outcome::of(std::move(found), Provenance::resolved);
    if (!every && o.certain()) {
        o.demote(); // some includer's is not here
    }
    return o;
}

// `Request.priority` is `def self.priority`, or a method `module_function` or
// `extend self` exposes (static in the facts): an instance method is not it.
void Lookup::ruby_class_call(std::string_view receiver, Outcome& o) const {
    const auto last = receiver.substr(receiver.rfind(':') + 1); // npos + 1 is 0
    if (!o.certain() || last.empty() || last.front() < 'A' || last.front() > 'Z') {
        return;
    }
    const auto target = o.targets.front();
    const auto& there = rec(target.file);
    if (target.def != extract::kNone && there.surface().defs.kind[target.def] == DefKind::method &&
        !there.is_static(target.def)) {
        o.demote();
    }
}

} // namespace ulsp::analysis::resolve
