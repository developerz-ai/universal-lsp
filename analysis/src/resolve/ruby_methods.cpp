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

bool Lookup::ruby_on_self(SymRef owner, std::string_view name, RefContext context, int depth,
                          std::vector<SymRef>& found) {
    constexpr int kMaxDepth = 4; // modules included in modules
    if (auto own = member_of(owner, name, context, 0); !own.empty()) {
        found.insert(found.end(), own.begin(), own.end());
        return true;
    }
    const auto& defs = rec(owner.file).surface().defs;
    if (defs.kind[owner.def] != DefKind::module || depth == kMaxDepth) {
        return false; // an ancestor that is not here, or method_missing
    }
    const auto module = consult(rec(owner.file).surface().str(defs.name[owner.def]));
    const auto uses = ws_.names.included(module);
    if (uses.size() > kCandidateCap || found.size() > kCandidateCap) {
        return false; // included everywhere: no answer worth its cost
    }
    bool every = true;
    bool any = false;
    for (const auto& use : uses) {
        const auto& there = rec(use.file);
        if (there.family != self_.family) {
            continue;
        }
        Lookup in(ws_, use.file, there.surface(), consulted_, stems_);
        if (in.proven_base(use.def) != owner) {
            continue;
        }
        any = true;
        if (there.surface().refs.enclosing[use.def] == extract::kNone) {
            every = false; // `Class.new { include M }`: what its self has is not known
            continue;
        }
        const SymRef includer{use.file, there.surface().refs.enclosing[use.def]};
        every = ruby_on_self(includer, name, context, depth + 1, found) && every;
    }
    return any && every;
}

Outcome Lookup::ruby_self_call(SymRef owner, std::string_view name, RefContext context) {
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

// `Request.priority` is `def self.priority`, or a module's own method
// (`module_function`, `extend self`): an instance method of that name is not it.
void Lookup::ruby_class_call(std::string_view receiver, Outcome& o) const {
    const auto last = receiver.substr(receiver.rfind(':') + 1); // npos + 1 is 0
    if (!o.certain() || last.empty() || last.front() < 'A' || last.front() > 'Z') {
        return;
    }
    const auto target = o.targets.front();
    const auto& there = rec(target.file);
    const auto& defs = there.surface().defs;
    if (target.def == extract::kNone || defs.kind[target.def] != DefKind::method ||
        there.is_static(target.def)) {
        return;
    }
    const auto owner = defs.parent[target.def];
    if (owner == extract::kNone || defs.kind[owner] != DefKind::module ||
        there.surface().str(defs.name[owner]) != last) {
        o.demote();
    }
}

} // namespace ulsp::analysis::resolve
