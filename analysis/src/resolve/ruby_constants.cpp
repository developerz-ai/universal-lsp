// A Ruby path's first constant where the nesting around the reference does
// not hold it. Ruby looks next in the ancestors of the class around it, its
// included modules and superclasses (RubyLookup::member), and only then at
// the top level.
//
// Assumption: an ancestor outside the workspace (a gem's `Minitest::Test`,
// `ActiveRecord::Base`) holds no constant the reference means, so the top
// level answers past it. One of the workspace that the lookup cannot pin
// down (two classes of its name) may: no certain answer.
#include "imports.hpp"
#include "lookup.hpp"
#include "ruby_lookup.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

namespace {

bool class_like(DefKind kind) {
    return kind == DefKind::class_ || kind == DefKind::module;
}

} // namespace

void prefer_zeitwerk(const Workspace& ws, std::string_view constant, std::vector<SymRef>& refs) {
    if (refs.size() < 2) {
        return;
    }
    const auto homes = zeitwerk_files(constant, ws.files);
    std::vector<SymRef> kept;
    for (const auto r : refs) {
        if (std::ranges::find(homes, r.file) != homes.end()) {
            kept.push_back(r);
        }
    }
    if (kept.size() == 1) {
        refs = std::move(kept);
    }
}

Outcome RubyLookup::maybe_past(SymRef owner, std::string_view text, RefContext context,
                               std::uint32_t enclosing, std::vector<SymRef> found) {
    const Question asked{lookup_.consult(text), owner.file, owner.def, context};
    if (!doubts_.contains(asked)) {
        return Outcome::of(std::move(found), Provenance::resolved);
    }
    if (!open_.contains(asked)) { // an answer every run has, beside one that may be
        auto o = Outcome::of(std::move(found), Provenance::resolved);
        o.demote();
        return o;
    }
    // What the lookup finds past the class: asked once per class, name and context.
    std::string key(text);
    key += ' ';
    key += std::to_string(owner.def);
    key += static_cast<char>('0' + static_cast<int>(context));
    auto cached = top_.find(key);
    if (cached == top_.end()) {
        auto past = lookup_.nested(text, context, enclosing);
        if (past.kind == Outcome::Kind::none) {
            past = lookup_.global(lookup_.consult(text), context, false, false, enclosing);
        }
        cached = top_.emplace(key, std::move(past.targets)).first;
    }
    found.insert(found.end(), cached->second.begin(), cached->second.end());
    auto o = Outcome::of(std::move(found), Provenance::resolved);
    o.demote();
    return o;
}

Outcome RubyLookup::inherited_path(std::string_view receiver, std::string_view name,
                                   RefContext context, std::uint32_t enclosing) {
    const auto owner = lookup_.owner_of(enclosing);
    if (!owner || receiver.empty()) {
        return {};
    }
    const auto cut = receiver.find(self_.sep);
    const auto first = receiver.substr(0, cut);
    Outcome none; // stops the lookup short of the top level, certain of nothing
    none.kind = Outcome::Kind::parked;
    // Adds the rest of the path, then `name`, in `holder`: each name in its
    // owner's ancestors, as Ruby looks. False where an unseen one may hold it.
    bool unsure = false; // through an ancestor that may not be there
    const auto rest_of = [&](SymRef holder, std::vector<SymRef>& found) {
        auto rest = cut == std::string_view::npos ? std::string_view{}
                                                  : receiver.substr(cut + self_.sep.size());
        std::vector<SymRef> at{holder};
        while (!at.empty()) {
            const bool last = rest.empty();
            const auto next = rest.find(self_.sep);
            const auto segment = last ? name : rest.substr(0, next);
            const auto asked = last ? context : RefContext::type;
            std::vector<SymRef> held;
            for (const auto h : at) {
                const auto members = lookup_.find_member(h, segment, asked, 0, false);
                if (!members) {
                    return false;
                }
                unsure =
                    unsure || doubts_.contains({lookup_.consult(segment), h.file, h.def, asked});
                held.insert(held.end(), members->begin(), members->end());
            }
            if (last) {
                found.insert(found.end(), held.begin(), held.end());
                return true;
            }
            std::erase_if(held, [&](SymRef h) {
                return !class_like(rec(h.file).surface().defs.kind[h.def]);
            });
            at = std::move(held);
            rest = next == std::string_view::npos ? std::string_view{}
                                                  : rest.substr(next + self_.sep.size());
        }
        return true;
    };
    // A base the workspace has a class of its name for, but none proven: it
    // may be one that holds the constant. Weighed once per class.
    const auto unpinned = [&] {
        const auto [at, fresh] = unpinned_.try_emplace(owner->def, false);
        if (!fresh) {
            return at->second;
        }
        bool any = false;
        for (const auto r : self_.bases.find(owner->def)) {
            ++ws_.candidates_examined;
            if (any || lookup_.proven_base(r)) {
                continue;
            }
            const auto sid = ws_.strings.find(self_.base(r).name);
            if (!sid) {
                continue; // nothing of the workspace has its name: a gem's
            }
            any = std::ranges::any_of(ws_.names.by_name(*sid), [&](const NameEntry& e) {
                ++ws_.candidates_examined;
                return e.family == self_.family && class_like(e.kind);
            });
        }
        unpinned_[owner->def] = any;
        return any;
    };
    const auto held = lookup_.find_member(*owner, first, RefContext::type, 0, false);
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
        const auto before = found.size();
        const auto qsid = ws_.strings.find(q);
        for (const auto& e : qsid ? ws_.names.by_qname(*qsid) : std::span<const NameEntry>{}) {
            ++ws_.candidates_examined;
            if (e.family == self_.family && e.global && lookup_.reachable(e) &&
                accepts(context, e.kind)) {
                found.push_back(e.ref);
            }
        }
        if (found.size() == before && !rest_of(a, found)) {
            return none; // an ancestor the workspace does not show may hold it
        }
    }
    const Question asked{lookup_.consult(first), owner->file, owner->def, RefContext::type};
    if (open_.contains(asked)) {
        // Held only through an ancestor that may not be there: the search goes
        // on to the top level's path, an answer too. Asked once per file.
        std::string q(receiver);
        q += self_.sep;
        q += name;
        q += static_cast<char>('0' + static_cast<int>(context));
        auto cached = top_.find(q);
        if (cached == top_.end()) {
            std::vector<SymRef> top;
            const auto qsid = ws_.strings.find(std::string_view(q).substr(0, q.size() - 1));
            for (const auto& e : qsid ? ws_.names.by_qname(*qsid) : std::span<const NameEntry>{}) {
                ++ws_.candidates_examined;
                if (e.family == self_.family && e.global && lookup_.reachable(e) &&
                    accepts(context, e.kind)) {
                    top.push_back(e.ref);
                }
                if (top.size() > kCandidateCap) {
                    break; // past the cap: no certain answer, and no more to look at
                }
            }
            cached = top_.emplace(q, std::move(top)).first;
        }
        found.insert(found.end(), cached->second.begin(), cached->second.end());
        auto o = Outcome::of(std::move(found), Provenance::resolved);
        o.demote();
        return o;
    }
    // The ancestor's holds the first name but not the rest: Ruby stops there.
    auto o = Outcome::of(std::move(found), Provenance::resolved);
    if (o.kind == Outcome::Kind::none) {
        return none;
    }
    if (held->size() > 1 || unsure || doubts_.contains(asked)) {
        o.demote();
    }
    return o;
}

} // namespace ulsp::analysis::resolve
