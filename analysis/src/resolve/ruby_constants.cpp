// A Ruby path's first constant where the nesting around the reference does
// not hold it. Ruby looks next in the ancestors of the class around it, its
// included modules and superclasses (RubyLookup::member), and only then at
// the top level.
//
// Assumption: an ancestor outside the workspace (a gem's `Minitest::Test`,
// `ActiveRecord::Base`) holds no constant the reference means, so the top
// level answers past it. One of the workspace that the lookup cannot pin
// down (two classes of its name) may, where one of them, or what that is
// built on, has a constant of the name: no certain answer then.
#include "cpp_paths.hpp"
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

bool RubyLookup::zeitwerk_certain(const std::vector<SymRef>& refs) {
    if (refs.size() != 1) {
        return false;
    }
    const SymRef r = refs.front();
    const auto key = std::pair{r.file, r.def};
    if (const auto it = zeitwerk_.find(key); it != zeitwerk_.end()) {
        return it->second;
    }
    auto& ws = lookup_.ws_;
    const std::string_view qname = ws.strings.str(ws.records[r.file].def_qname[r.def]);
    const auto homes = zeitwerk_files(qname, ws.files);
    const bool home = std::ranges::find(homes, r.file) != homes.end();
    zeitwerk_.emplace(key, home);
    return home;
}

Outcome RubyLookup::local_constant(Outcome found, std::uint32_t enclosing) {
    if (!found.certain()) {
        return found;
    }
    const auto target = found.targets.front();
    const auto& defs = self_.surface().defs;
    // A lexical nesting names this exact namespace body, even when another file
    // reopens it. A sibling constant has no such binding to its local definition.
    for (auto scope = enclosing; scope != extract::kNone; scope = defs.parent[scope]) {
        if (target == SymRef{lookup_.file_, scope}) {
            return found;
        }
    }
    const auto entries = ws_.names.by_qname(rec(target.file).def_qname[target.def]);
    if (entries.size() > std::size_t{4} * kCandidateCap) {
        Outcome o;
        o.kind = Outcome::Kind::over_cap;
        o.count = static_cast<std::uint32_t>(entries.size());
        return o;
    }
    std::vector<SymRef> all;
    for (const auto& e : entries) {
        ++ws_.candidates_examined;
        if (e.family == self_.family && lookup_.reachable(e) &&
            accepts(RefContext::constant, e.kind) && lookup_.same_language(e)) {
            all.push_back(e.ref);
        }
    }
    return Outcome::of(std::move(all), Provenance::resolved);
}

Outcome RubyLookup::maybe_past(SymRef owner, std::string_view text, RefContext context,
                               std::uint32_t enclosing, std::vector<SymRef> found) {
    const auto asked = question(text, owner, context);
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
    key += !on_class_ ? '?' : *on_class_ ? '.' : '#';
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

bool RubyLookup::may_be_base(SymRef value, const BaseRef& base, FileId file) const {
    const auto& there = rec(value.file);
    const auto& defs = there.surface().defs;
    const auto parent = defs.parent[value.def];
    if (const auto in = cpp_last(base.receiver); !in.empty()) {
        return parent != extract::kNone && there.surface().str(defs.name[parent]) == in;
    }
    if (parent == extract::kNone) {
        return true;
    }
    const auto& record = rec(file);
    auto at = base.enclosing;
    while (at != extract::kNone && record.def_qname[at] != there.def_qname[parent]) {
        at = record.surface().defs.parent[at];
    }
    return at != extract::kNone;
}

bool RubyLookup::any_may_hold(SymRef owner, std::string_view name) {
    constexpr std::size_t most_classes = 256; // of a base called `Base`: too many to look at
    const std::pair key{owner.def, lookup_.consult(name)};
    const auto [known, fresh] = may_hold_.try_emplace(key, true);
    if (!fresh) {
        return known->second;
    }
    std::vector<SymRef> classes{owner};
    std::set<Sid> qnames;                                  // theirs
    std::set<std::pair<Sid, std::string_view>> bases_seen; // by name, and what it is written in
    std::vector<Sid> holders;                              // of a constant a bare base may be
    for (std::size_t i = 0; i < classes.size(); ++i) {     // grows on the way
        const auto cls = classes[i];
        if (classes.size() > most_classes ||
            !lookup_.direct_members(cls, name, RefContext::constant, false).empty()) {
            return true;
        }
        qnames.insert(rec(cls.file).def_qname[cls.def]);
        for (const auto& mixins : mixed_into(cls, false)) {
            for (const auto row : mixins.rows) {
                const auto base = rec(mixins.file).base(row);
                const auto sid = lookup_.consult(base.name);
                const bool again = !bases_seen.emplace(sid, base.receiver).second;
                for (const auto& e : ws_.names.by_name(sid)) {
                    ++ws_.candidates_examined;
                    if (e.family != self_.family) {
                        continue;
                    }
                    if (class_like(e.kind) && !again) {
                        classes.push_back(e.ref);
                    }
                    if (e.kind != DefKind::constant) {
                        continue;
                    }
                    if (may_be_base(e.ref, base, mixins.file)) {
                        return true;
                    }
                    if (base.receiver.empty()) { // or one of them hands it on
                        const auto& record = rec(e.ref.file);
                        holders.push_back(
                            record.def_qname[record.surface().defs.parent[e.ref.def]]);
                    }
                }
            }
        }
    }
    return may_hold_[key] =
               std::ranges::any_of(holders, [&](Sid holder) { return qnames.contains(holder); });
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
                unsure = unsure || doubts_.contains(question(segment, h, asked));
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
        return unpinned() && any_may_hold(*owner, first) ? none : Outcome{};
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
    const auto asked = question(first, *owner, RefContext::type);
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
    keep_asked(found);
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
