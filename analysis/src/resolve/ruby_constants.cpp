// A Ruby path's first constant where the nesting around the reference does
// not hold it. Ruby looks next in the ancestors of the class around it, its
// included modules and superclasses (Lookup::ruby_member), and only then at
// the top level.
//
// Assumption: an ancestor outside the workspace (a gem's `Minitest::Test`,
// `ActiveRecord::Base`) holds no constant the reference means, so the top
// level answers past it. One of the workspace that the lookup cannot pin
// down (two classes of its name) may: no certain answer.
#include "lookup.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

namespace {

bool class_like(DefKind kind) {
    return kind == DefKind::class_ || kind == DefKind::module;
}

} // namespace

Outcome Lookup::ruby_maybe_past(SymRef owner, std::string_view text, RefContext context,
                                std::uint32_t enclosing, std::vector<SymRef> found) {
    if (self_.language != "ruby" ||
        !ruby_doubts_.contains({consult(text), owner.file, owner.def, context})) {
        return Outcome::of(std::move(found), Provenance::resolved);
    }
    auto past = nested(text, context, enclosing);
    if (past.kind == Outcome::Kind::none) {
        past = global(consult(text), context, false, false, enclosing);
    }
    found.insert(found.end(), past.targets.begin(), past.targets.end());
    auto o = Outcome::of(std::move(found), Provenance::resolved);
    o.demote();
    return o;
}

Outcome Lookup::ruby_inherited_path(std::string_view receiver, std::string_view name,
                                    RefContext context, std::uint32_t enclosing) {
    const auto owner = owner_of(enclosing);
    if (!owner || receiver.empty()) {
        return {};
    }
    const auto cut = receiver.find(self_.sep);
    const auto first = receiver.substr(0, cut);
    Outcome none; // stops the lookup short of the top level, certain of nothing
    none.kind = Outcome::Kind::parked;
    // A base the workspace has a class of its name for, but none proven: it
    // may be one that holds the constant. Weighed once per class.
    const auto unpinned = [&] {
        const auto [at, fresh] = ruby_unpinned_.try_emplace(owner->def, false);
        if (!fresh) {
            return at->second;
        }
        bool any = false;
        for (const auto r : self_.bases.find(owner->def)) {
            ++ws_.candidates_examined;
            if (any || proven_base(r)) {
                continue;
            }
            const auto sid = ws_.strings.find(facts_.str(facts_.refs.name[r]));
            if (!sid) {
                continue; // nothing of the workspace has its name: a gem's
            }
            any = std::ranges::any_of(ws_.names.by_name(*sid), [&](const NameEntry& e) {
                ++ws_.candidates_examined;
                return e.family == self_.family && class_like(e.kind);
            });
        }
        ruby_unpinned_[owner->def] = any;
        return any;
    };
    const auto held = find_member(*owner, first, RefContext::type, 0, false);
    if (!held || held->empty()) {
        return unpinned() ? none : Outcome{};
    }
    std::vector<SymRef> found;
    for (const auto a : *held) {
        const auto& facts = rec(a.file).surface();
        std::string q(facts.str(facts.defs.qualified_name[a.def]));
        if (cut != std::string_view::npos) {
            q += receiver.substr(cut);
        }
        q += self_.sep;
        q += name;
        const auto qsid = ws_.strings.find(q);
        if (!qsid) {
            continue;
        }
        for (const auto& e : ws_.names.by_qname(*qsid)) {
            ++ws_.candidates_examined;
            if (e.family == self_.family && e.global && reachable(e) && accepts(context, e.kind)) {
                found.push_back(e.ref);
            }
        }
    }
    // The ancestor's holds the first name but not the rest: Ruby stops there.
    auto o = Outcome::of(std::move(found), Provenance::resolved);
    if (o.kind == Outcome::Kind::none) {
        return none;
    }
    if (ruby_doubts_.contains({consult(first), owner->file, owner->def, RefContext::type})) {
        // An ancestor that may not be there: the top level's path is an answer too.
        if (const auto qsid = ws_.strings.find(std::string(receiver) + std::string(self_.sep) +
                                               std::string(name))) {
            for (const auto& e : ws_.names.by_qname(*qsid)) {
                ++ws_.candidates_examined;
                if (e.family == self_.family && e.global && reachable(e) &&
                    accepts(context, e.kind)) {
                    o.targets.push_back(e.ref);
                }
            }
        }
        o = Outcome::of(std::move(o.targets), Provenance::resolved);
        o.demote();
    } else if (held->size() > 1) {
        o.demote();
    }
    return o;
}

} // namespace ulsp::analysis::resolve
