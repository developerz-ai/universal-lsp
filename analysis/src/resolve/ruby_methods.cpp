// Ruby methods. A bare call is a call on self: the class around it answers,
// with its ancestors, never the class that one is written in. In a module,
// self is whatever includes the module.
#include "closed_sets.hpp"
#include "lookup.hpp"
#include "quoted_programs.hpp"
#include "records.hpp"
#include "ruby_lookup.hpp"

#include <algorithm>
#include <optional>
#include <span>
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

/// `Repo`, `Shop::Repo`; not `Repo.new`, which is what that gives.
bool names_constant(std::string_view receiver) {
    const auto last = receiver.substr(receiver.rfind(':') + 1); // npos + 1 is 0
    return !last.empty() && last.front() >= 'A' && last.front() <= 'Z' &&
           last.find_first_not_of(
               "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") ==
               std::string_view::npos;
}

} // namespace

RubyLookup::RubyLookup(Lookup& lookup) : lookup_(lookup), ws_(lookup.ws_), self_(lookup.self_) {}

bool RubyLookup::extended(SymRef cls, int depth) {
    constexpr int kMaxDepth = 8; // superclasses: far past a real chain, and a cycle ends
    if (depth > kMaxDepth) {
        return true; // not asked: it may be
    }
    // A module of the workspace called `name` has a `new`, or may: one of a
    // gem (none here has its name) is assumed to have none, as its constants are.
    const auto may_make = [&](std::string_view name) {
        const auto sid = ws_.strings.find(name);
        lookup_.consult(name);
        return sid && std::ranges::any_of(ws_.names.by_name(*sid), [&](const NameEntry& e) {
                   ++ws_.candidates_examined;
                   if (e.family != self_.family ||
                       (e.kind != DefKind::class_ && e.kind != DefKind::module)) {
                       return false;
                   }
                   const auto made = lookup_.find_member(e.ref, "new", RefContext::call, 0, false);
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
            if (may_make(rec(e.ref.file).base(r).name)) {
                return true;
            }
        }
        // A superclass's singleton class is an ancestor of this one's.
        Lookup there(ws_, e.ref.file, facts, lookup_.consulted_, lookup_.stems_);
        for (const auto r : rec(e.ref.file).bases.find(e.ref.def)) {
            const auto base = there.proven_base(r);
            if (base && rec(base->file).surface().defs.kind[base->def] == DefKind::class_ &&
                extended(*base, depth + 1)) {
                return true;
            }
        }
    }
    return false;
}

void RubyLookup::ask(std::uint32_t ref) {
    const auto& refs = lookup_.facts_.refs;
    const auto& defs = lookup_.facts_.defs;
    const auto receiver = lookup_.facts_.str(refs.receiver[ref]);
    on_class_.reset();
    on_a_value_ = !receiver.empty() && receiver != "self" && receiver != "super";
    if (refs.context[ref] != RefContext::call) {
        return;
    }
    if (names_constant(receiver)) {
        on_class_ = true;
        return;
    }
    if (!receiver.empty() && receiver != "self") {
        return; // a value: its type tells (ask_of), if any does
    }
    auto def = scope_of(lookup_.facts_, ref);
    while (def != extract::kNone && defs.kind[def] != DefKind::method &&
           !extract::owns_members(defs.kind[def])) {
        def = defs.parent[def];
    }
    if (def == extract::kNone) {
        return;
    }
    if (extract::owns_members(defs.kind[def]) || self_.is_static(def)) {
        on_class_ = true; // a class's body runs on the class
        return;
    }
    // Who includes a module has its `def f` in its instances, who extends it has it itself.
    const auto owner = lookup_.owner_of(def);
    if (owner && extract::names_type(rec(owner->file).surface().defs.kind[owner->def])) {
        on_class_ = false;
    }
}

Outcome Lookup::registered_call(std::uint32_t ref, const Outcome& ordinary) {
    const auto& refs = facts_.refs;
    if (self_.language != "ruby" || refs.context[ref] != RefContext::call) {
        return {};
    }
    const auto name = facts_.str(refs.name[ref]);
    const auto target = rules_of(ws_, facts_.language).run_target(name);
    QuotedPrograms quoted(*this);
    if (target.empty() || quoted.closed(ref)) {
        return {};
    }
    consult(name);
    consult(target);
    if (ordinary.certain() && ordinary.provenance == Provenance::resolved) {
        return {};
    }
    const auto passed = std::exchange(passed_, std::nullopt);
    const auto at = std::exchange(at_, refs.range[ref].bytes.begin);
    auto out = ruby().registered_call(ref, target);
    passed_ = passed;
    at_ = at;
    quoted.hide(ref, out);
    if (refs.guarded[ref] != 0) {
        out.demote();
    }
    return out;
}

Outcome RubyLookup::registered_call(std::uint32_t ref, std::string_view target) {
    const auto receiver = lookup_.facts_.str(lookup_.facts_.refs.receiver[ref]);
    if (!names_constant(receiver)) {
        return {};
    }
    const auto enclosing = scope_of(lookup_.facts_, ref);
    const auto classes = lookup_.types_named(receiver, enclosing);
    if (!classes.found()) {
        return classes;
    }
    const auto side = std::exchange(on_class_, false);
    const auto value = std::exchange(on_a_value_, false);
    std::vector<SymRef> methods;
    bool doubt = !classes.certain() || classes.provenance != Provenance::resolved;
    for (const auto owner : classes.targets) {
        if (rec(owner.file).surface().defs.kind[owner.def] != DefKind::class_) {
            continue;
        }
        auto found = lookup_.member_of(owner, target, RefContext::call, 0);
        const auto asked = question(target, owner, RefContext::call);
        doubt = doubt || doubts_.contains(asked) || open_.contains(asked);
        for (const auto m : found) {
            if (m.def != extract::kNone &&
                rec(m.file).surface().defs.kind[m.def] == DefKind::method &&
                !rec(m.file).is_static(m.def)) {
                methods.push_back(m);
            }
        }
    }
    on_class_ = side;
    on_a_value_ = value;
    auto out = Outcome::of(std::move(methods), classes.provenance);
    if (doubt) {
        out.demote();
    }
    if (out.found() || out.kind == Outcome::Kind::over_cap) {
        out.count = std::max(out.count, classes.count);
    }
    return out;
}

void RubyLookup::keep_asked(std::vector<SymRef>& found) const {
    const auto other = [&](SymRef m) { return other_side(m); };
    if (!std::ranges::all_of(found, other)) {
        std::erase_if(found, other);
    }
}

void RubyLookup::instance_call(Outcome& o) const {
    if (on_class_ == false) {
        doubt_other_side(o);
    }
}

void RubyLookup::bare_call(Outcome& o, std::string_view given) {
    if (!o.found()) {
        return;
    }
    if (on_another(given)) {
        o.demote();
    } else if (on_class_ == true && given.find(extract::kOwnBlock) == std::string_view::npos) {
        doubt_other_side(o); // `setup :x` in the body of a class whose base has a `def setup`
    }
}

void RubyLookup::doubt_other_side(Outcome& o) const {
    o.demote_if([&](SymRef target) { // a module's may be exposed both ways (`module_function`)
        if (!other_side(target)) {
            return false;
        }
        const auto& defs = rec(target.file).surface().defs;
        const auto owner = defs.parent[target.def];
        return owner != extract::kNone && extract::names_type(defs.kind[owner]);
    });
}

RubyLookup::Question RubyLookup::question(std::string_view name, SymRef owner, RefContext context) {
    const bool method = context == RefContext::call;
    return {lookup_.consult(name), owner.file, owner.def, context,
            method ? on_class_ : std::nullopt};
}

std::vector<SymRef> RubyLookup::own_methods(SymRef owner, std::string_view name,
                                            RefContext context) {
    auto found = lookup_.direct_members(owner, name, context, false);
    if (context != RefContext::call) {
        return found;
    }
    if (rec(owner.file).surface().defs.kind[owner.def] == DefKind::module) {
        keep_asked(found); // `extend self` may expose the other: kept where it is alone
    } else {
        std::erase_if(found, [&](SymRef m) { return other_side(m); });
    }
    return found;
}

std::optional<std::vector<SymRef>> RubyLookup::member(SymRef owner, std::string_view name,
                                                      RefContext context) {
    const auto key = question(name, owner, context);
    if (const auto asked = members_.find(key); asked != members_.end()) {
        return asked->second;
    }
    const bool on_class = context == RefContext::call && on_class_ == true;
    if (!prepended(owner, on_class)) {
        // Its own comes first: no need to know its ancestors.
        if (auto own = own_methods(owner, name, context); !own.empty()) {
            return members_[key] = std::move(own);
        }
    }
    members_[key] = std::vector<SymRef>{}; // what a module that includes itself is told
    Answer answer;
    if (on_class) {
        class_methods(owner, name, true, answer);
    }
    if (answer.found.empty()) {
        const bool instance = context == RefContext::call && on_class_ == false;
        answer =
            first(ancestors(owner), name, context, instance ? std::optional(false) : std::nullopt);
    }
    if (answer.again) {
        // Its own, in another file: found by its qualified name, as before (Lookup::nested).
        const auto own = rec(owner.file).def_qname[owner.def];
        std::erase_if(answer.found, [&](SymRef m) {
            const auto parent = rec(m.file).surface().defs.parent[m.def];
            return parent != extract::kNone && rec(m.file).def_qname[parent] == own;
        });
    }
    if (answer.found.empty() && answer.unseen) {
        members_[key] = std::nullopt; // one that is not here may have it
        return std::nullopt;
    }
    // Two ways to one method (`include M if x`, and in the superclass) are one answer.
    std::ranges::sort(answer.found, {}, position);
    const auto twice = std::ranges::unique(answer.found);
    answer.found.erase(twice.begin(), twice.end());
    if (answer.doubt && !answer.found.empty()) {
        doubts_.insert(key);
    }
    if (!answer.sure && !answer.found.empty()) {
        open_.insert(key); // without it, the search goes on past the class
    }
    return members_[key] = std::move(answer.found);
}

bool RubyLookup::includers_of(SymRef module, std::vector<SymRef>& includers) {
    const auto& record = rec(module.file);
    const auto name = lookup_.consult(record.surface().str(record.surface().defs.name[module.def]));
    const auto uses = ws_.included(self_.family, name);
    if (uses.size() > kCandidateCap) {
        return false; // included everywhere: no answer worth its cost
    }
    bool every = true;
    for (const auto& use : uses) {
        const auto& there = rec(use.file);
        Lookup in(ws_, use.file, there.surface(), lookup_.consulted_, lookup_.stems_);
        if (in.proven_base(use.base) != module) {
            continue;
        }
        if (const auto around = there.base(use.base).enclosing; around == extract::kNone) {
            every = false; // `Class.new { include M }`: what its self has is not known
            auto p = Provenance::resolved;
            const auto base = there.base(use.base);
            in.at_ = base.begin;
            // `C.include(M)`; of `C.extend(M)` the self is C, as of an `extend M` in its body.
            const bool of_instances =
                !base.into.empty() && !extract::of_singleton_class(base.mixin);
            if (const auto cls =
                    of_instances ? in.type_named(base.into, extract::kNone, p) : std::nullopt) {
                includers.push_back(*cls);
            }
        } else {
            includers.push_back({use.file, around});
        }
    }
    return every;
}

bool RubyLookup::on_self(SymRef owner, std::string_view name, RefContext context, int depth,
                         Self& self) {
    constexpr int kMaxDepth = 4; // modules included in modules
    const auto key = std::uint64_t{owner.file} << 32U | owner.def;
    if (const auto seen = self.seen.find(key); seen != self.seen.end()) {
        return seen->second; // asked through another module, or included by itself
    }
    const auto own = lookup_.member_of(owner, name, context, 0);
    self.found.insert(self.found.end(), own.begin(), own.end());
    self.doubt = self.doubt || doubts_.contains(question(name, owner, context));
    self.seen[key] = !own.empty();
    if (rec(owner.file).surface().defs.kind[owner.def] != DefKind::module || depth == kMaxDepth ||
        self.found.size() > kCandidateCap) {
        return !own.empty(); // else an ancestor that is not here, or method_missing
    }
    std::vector<SymRef> includers;
    bool every = includers_of(owner, includers);
    for (const auto includer : includers) {
        // Where the module answers, an includer that shows nothing of its own
        // has that answer; what is found in one, or beside the module, is another.
        const bool has = on_self(includer, name, context, depth + 1, self);
        const bool is_class =
            rec(includer.file).surface().defs.kind[includer.def] != DefKind::module;
        every = every && (has || (is_class && !own.empty()));
    }
    every = every && (!own.empty() || !includers.empty());
    self.seen[key] = every;
    return every;
}

Outcome RubyLookup::self_call(SymRef owner, std::string_view name, RefContext context,
                              bool on_class) {
    lookup_.consult(name);
    Self self;
    bool every = on_self(owner, name, context, 0, self);
    if (on_class && self.found.empty()) {
        // `def self.open; tally; end`: what `extend M` in the class's body
        // gives the class itself (facts.scm credits it to no definition).
        auto order = singleton_order(owner);
        std::erase_if(order, [&](const RubyAncestor& each) { return each.ref == owner; });
        auto given = first(order, name, context);
        every = given.found.empty() || given.sure;
        // `extend M if x`: the class may not have M's; a gem's may stand before.
        self.doubt = self.doubt || given.doubt;
        self.found = std::move(given.found);
    }
    auto o = Outcome::of(std::move(self.found), Provenance::resolved);
    o.closed = o.kind == Outcome::Kind::candidates && ClosedSets::one_name(lookup_, o.targets);
    if (!every || self.doubt) {
        o.demote(); // some includer's is not here, or a module that may have it
    }
    return o;
}

// `Request.priority` is `def self.priority`, or a method `module_function` or
// `extend self` exposes (static in the facts): an instance method is not it.
void RubyLookup::class_call(std::string_view receiver, Outcome& o) {
    if (!names_constant(receiver)) {
        return;
    }
    if (!o.certain()) { // not looked into: of several it may be none
        o.demote();
        return;
    }
    const auto target = o.targets.front();
    const auto& there = rec(target.file);
    if (target.def == extract::kNone || there.surface().defs.kind[target.def] != DefKind::method) {
        return;
    }
    // Found by its qualified name, which knows nothing of `class << self; prepend M; end`.
    const SymRef owner{target.file, there.surface().defs.parent[target.def]};
    const auto name = there.surface().str(there.surface().defs.name[target.def]);
    if (owner.def != extract::kNone && prepended(owner, true)) {
        auto all = member(owner, name, RefContext::call).value_or(std::vector<SymRef>{target});
        o = Outcome::of(std::move(all), Provenance::resolved);
        if (doubts_.contains(question(name, owner, RefContext::call))) {
            o.demote();
        }
        doubt_other_side(o);
    } else if (!there.is_static(target.def)) {
        o.demote();
    }
}

} // namespace ulsp::analysis::resolve
