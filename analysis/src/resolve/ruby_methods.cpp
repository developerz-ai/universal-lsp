// Ruby methods. A bare call is a call on self: the class around it answers,
// with its ancestors, never the class that one is written in. In a module,
// self is whatever includes the module.
#include "lookup.hpp"

#include <algorithm>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

namespace {

std::pair<FileId, std::uint32_t> position(SymRef s) {
    return {s.file, s.def};
}

} // namespace

std::optional<std::vector<SymRef>> Lookup::ruby_member(SymRef owner, std::string_view name,
                                                       RefContext context, int depth) {
    constexpr int kMaxDepth = 32; // far past a real chain: each ancestor is asked once
    const RubyQuestion key{consult(name), owner.file, owner.def, context};
    if (const auto asked = ruby_members_.find(key); asked != ruby_members_.end()) {
        return asked->second;
    }
    if (depth > kMaxDepth) {
        return std::nullopt;
    }
    auto found = direct_members(owner, name, context, false);
    ruby_members_[key] = found; // what a module that includes itself is told
    if (!found.empty()) {
        return found;
    }
    const auto& o = rec(owner.file);
    Lookup there(ws_, owner.file, o.surface(), consulted_, stems_);
    std::vector<SymRef> mixed_in;
    // Through an `include` that may not have run (`include M if x`), here or
    // in a module included: an answer, never one that ends the search.
    std::vector<SymRef> maybe;
    bool doubt = false;
    for (const auto r : o.bases.find(owner.def)) {
        const bool guarded = o.surface().refs.guarded[r] != 0;
        const auto base = there.proven_base(r).value_or(owner);
        const auto inherited =
            base != owner ? ruby_member(base, name, context, depth + 1) : std::nullopt;
        if (!inherited) {
            if (!guarded && found.empty() && mixed_in.empty()) {
                ruby_members_[key] = std::nullopt;
                return std::nullopt; // an unknown one may have it
            }
            doubt = true; // a module included later stands before what is known
            continue;
        }
        const RubyQuestion asked{std::get<0>(key), base.file, base.def, context};
        doubt = doubt || ruby_doubts_.contains(asked);
        // A module stands before the superclass, and of two modules the last
        // one included: `prepend` can change which, so each is an answer.
        const bool mixin = rec(base.file).surface().defs.kind[base.def] == DefKind::module;
        // `include` brings no `def self.store`; one `module_function` exposes it
        // does, and the facts say the same of both.
        doubt = doubt || (mixin && std::ranges::any_of(*inherited, [&](SymRef m) {
                              return rec(m.file).is_static(m.def);
                          }));
        auto& into = guarded || ruby_open_.contains(asked) ? maybe : mixin ? mixed_in : found;
        into.insert(into.end(), inherited->begin(), inherited->end());
    }
    if (!mixed_in.empty()) {
        found = std::move(mixed_in);
    }
    // With it, its answer; without it, the others', or none: then the search
    // goes on past the class. Both, neither certain.
    const bool open = found.empty() && !maybe.empty();
    doubt = doubt || !maybe.empty();
    found.insert(found.end(), maybe.begin(), maybe.end());
    // Two modules may have it from the same third: once per way to it, the
    // answer would double with each layer.
    std::ranges::sort(found, {}, position);
    const auto twice = std::ranges::unique(found);
    found.erase(twice.begin(), twice.end());
    if (doubt && !found.empty()) {
        ruby_doubts_.insert(key);
    }
    if (open) {
        ruby_open_.insert(key);
    }
    ruby_members_[key] = found;
    return found;
}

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
                          RubySelf& self) {
    constexpr int kMaxDepth = 4; // modules included in modules
    const auto key = std::uint64_t{owner.file} << 32U | owner.def;
    if (const auto seen = self.seen.find(key); seen != self.seen.end()) {
        return seen->second; // asked through another module, or included by itself
    }
    const auto own = member_of(owner, name, context, 0);
    self.found.insert(self.found.end(), own.begin(), own.end());
    self.doubt =
        self.doubt || ruby_doubts_.contains({consult(name), owner.file, owner.def, context});
    self.seen[key] = !own.empty();
    if (rec(owner.file).surface().defs.kind[owner.def] != DefKind::module || depth == kMaxDepth ||
        self.found.size() > kCandidateCap) {
        return !own.empty(); // else an ancestor that is not here, or method_missing
    }
    std::vector<SymRef> includers;
    bool every = ruby_includers(owner, includers);
    for (const auto includer : includers) {
        // Where the module answers, an includer that shows nothing of its own
        // has that answer; what is found in one, or beside the module, is another.
        const bool has = ruby_on_self(includer, name, context, depth + 1, self);
        const bool is_class =
            rec(includer.file).surface().defs.kind[includer.def] != DefKind::module;
        every = every && (has || (is_class && !own.empty()));
    }
    every = every && (!own.empty() || !includers.empty());
    self.seen[key] = every;
    return every;
}

Outcome Lookup::ruby_self_call(SymRef owner, std::string_view name, RefContext context) {
    consult(name);
    RubySelf self;
    const bool every = ruby_on_self(owner, name, context, 0, self);
    auto o = Outcome::of(std::move(self.found), Provenance::resolved);
    if ((!every || self.doubt) && o.certain()) {
        o.demote(); // some includer's is not here, or a module that may have it
    }
    return o;
}

// `Request.priority` is `def self.priority`, or a method `module_function` or
// `extend self` exposes (static in the facts): an instance method is not it.
void Lookup::ruby_class_call(std::string_view receiver, Outcome& o) const {
    const auto last = receiver.substr(receiver.rfind(':') + 1); // npos + 1 is 0
    if (!o.certain() || last.empty() || last.front() < 'A' || last.front() > 'Z' ||
        last.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") !=
            std::string_view::npos) {
        return; // `Repo.new.find`: called on what `Repo.new` gives, not on the class
    }
    const auto target = o.targets.front();
    const auto& there = rec(target.file);
    if (target.def != extract::kNone && there.surface().defs.kind[target.def] == DefKind::method &&
        !there.is_static(target.def)) {
        o.demote();
    }
}

} // namespace ulsp::analysis::resolve
