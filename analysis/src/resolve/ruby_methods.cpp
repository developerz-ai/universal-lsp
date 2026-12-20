// Ruby methods. A bare call is a call on self: the class around it answers,
// with its ancestors, never the class that one is written in. In a module,
// self is whatever includes the module.
#include "lookup.hpp"
#include "records.hpp"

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

bool Lookup::ruby_extended(SymRef cls, int depth) {
    constexpr int kMaxDepth = 8; // superclasses: far past a real chain, and a cycle ends
    if (depth > kMaxDepth) {
        return true; // not asked: it may be
    }
    // A module of the workspace called `name` has a `new`, or may: one of a
    // gem (none here has its name) is assumed to have none, as its constants are.
    const auto may_make = [&](std::string_view name) {
        const auto sid = ws_.strings.find(name);
        consult(name);
        return sid && std::ranges::any_of(ws_.names.by_name(*sid), [&](const NameEntry& e) {
                   ++ws_.candidates_examined;
                   if (e.family != self_.family ||
                       (e.kind != DefKind::class_ && e.kind != DefKind::module)) {
                       return false;
                   }
                   const auto made = find_member(e.ref, "new", RefContext::call, 0, false);
                   return !made || !made->empty();
               });
    };
    for (const auto& e : ws_.names.by_qname(rec(cls.file).def_qname[cls.def])) {
        ++ws_.candidates_examined;
        if (e.family != self_.family || e.kind != DefKind::class_) {
            continue;
        }
        const auto& facts = rec(e.ref.file).surface();
        for (const auto r : rec(e.ref.file).extends.find(e.ref.def)) {
            ++ws_.candidates_examined;
            if (may_make(facts.str(facts.refs.name[r]))) {
                return true;
            }
        }
        // A superclass's singleton class is an ancestor of this one's.
        Lookup there(ws_, e.ref.file, facts, consulted_, stems_);
        for (const auto r : rec(e.ref.file).bases.find(e.ref.def)) {
            const auto base = there.proven_base(r);
            if (base && rec(base->file).surface().defs.kind[base->def] == DefKind::class_ &&
                ruby_extended(*base, depth + 1)) {
                return true;
            }
        }
    }
    return false;
}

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
    bool doubt = false;       // about a module's answer: an unknown base may stand before it
    bool super_doubt = false; // about the superclass's, which every module stands before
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
        // A module stands before the superclass, and of two modules the last
        // one included: `prepend` can change which, so each is an answer.
        const bool mixin = rec(base.file).surface().defs.kind[base.def] == DefKind::module;
        bool& doubted = mixin ? doubt : super_doubt;
        doubted = doubted || ruby_doubts_.contains(asked);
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
    } else {
        doubt = doubt || super_doubt;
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

Outcome Lookup::ruby_self_call(SymRef owner, std::string_view name, RefContext context,
                               bool on_class) {
    consult(name);
    RubySelf self;
    bool every = ruby_on_self(owner, name, context, 0, self);
    if (on_class && self.found.empty()) {
        // `def self.open; tally; end`: what `extend M` in the class's body
        // gives the class itself (facts.scm credits it to no definition).
        const auto& record = rec(owner.file);
        Lookup there(ws_, owner.file, record.surface(), consulted_, stems_);
        every = true;
        for (const auto r : record.extends.find(owner.def)) {
            ++ws_.candidates_examined;
            const auto module = there.proven_base(r);
            const auto got = module ? ruby_member(*module, name, context, 1) : std::nullopt;
            every = every && got.has_value(); // a gem's may have it, and stand before
            if (module && got && !got->empty()) {
                self.found.insert(self.found.end(), got->begin(), got->end());
                // `extend M if x`: the class may not have M's. `extend` copies
                // no `def self.tally`, and one `module_function` exposes it
                // does: the facts say the same of both.
                self.doubt =
                    self.doubt || record.surface().refs.guarded[r] != 0 ||
                    std::ranges::any_of(*got,
                                        [&](SymRef m) { return rec(m.file).is_static(m.def); }) ||
                    ruby_doubts_.contains({consult(name), module->file, module->def, context});
            }
        }
    }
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
