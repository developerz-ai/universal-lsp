// RubyLookup's answer to "may this class have that constant", where no base of it is proven.
#include "ruby_built_on.hpp"

#include "cpp_paths.hpp"
#include "lookup.hpp"
#include "ruby_lookup.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;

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

bool RubyLookup::weigh_constants(std::span<const SymRef> values, const BaseRef& base, FileId file,
                                 std::vector<Sid>& holders) const {
    for (const auto value : values) {
        if (may_be_base(value, base, file)) {
            return true;
        }
        if (base.receiver.empty()) { // or a class between hands it on
            const auto& there = rec(value.file);
            holders.push_back(there.def_qname[there.surface().defs.parent[value.def]]);
        }
    }
    return false;
}

void RubyLookup::walk_built_on(Sid name, RubyBuiltOn& out) {
    constexpr std::size_t most_classes = 256; // of a base called `Base`: too many to look at
    std::map<Sid, std::vector<SymRef>> met;   // a base's name -> the constants called so
    const auto constants = [&](Sid called) -> const std::vector<SymRef>& {
        const auto [known, fresh] = met.try_emplace(called);
        if (fresh) {
            out.names.push_back(called);
            std::vector<SymRef> classes;
            for (const auto& e : ws_.names.by_name(called)) {
                ++ws_.candidates_examined;
                if (e.family == self_.family && class_like(e.kind)) {
                    classes.push_back(e.ref);
                } else if (e.family == self_.family && e.kind == DefKind::constant) {
                    known->second.push_back(e.ref);
                }
            }
            if (classes.size() <= most_classes) { // else it does not look at them
                classes = in_own_order(ws_, std::move(classes));
            }
            out.classes.insert(out.classes.end(), classes.begin(), classes.end());
        }
        return known->second;
    };
    out.constants = constants(name);
    out.anything = true;                                   // until every one of them is known
    for (std::size_t i = 0; i < out.classes.size(); ++i) { // grows on the way
        if (out.classes.size() > most_classes) {
            return;
        }
        const auto cls = out.classes[i];
        out.names.push_back(rec(cls.file).def_name[cls.def]);
        out.qnames.insert(rec(cls.file).def_qname[cls.def]);
        for (const auto& mixins : mixed_into(cls, false)) {
            for (const auto row : mixins.rows) {
                const auto base = rec(mixins.file).base(row);
                if (weigh_constants(constants(ws_.strings.intern(base.name)), base, mixins.file,
                                    out.holders)) {
                    return;
                }
            }
        }
    }
    out.anything = false;
}

RubyBuiltOn& RubyLookup::built_on(std::string_view name) {
    const auto sid = lookup_.consult(name);
    const auto [known, fresh] = ws_.ruby_built_on.try_emplace({self_.family, sid});
    if (fresh) {
        walk_built_on(sid, known->second);
    }
    for (const auto asked : known->second.names) {
        lookup_.consulted_.insert(asked);
    }
    return known->second;
}

const RubyLookup::Bases& RubyLookup::bases_of(std::uint32_t owner) {
    const auto [known, fresh] = bases_of_.try_emplace(owner);
    auto& [called, anything] = known->second;
    if (!fresh) {
        return known->second;
    }
    std::vector<Sid> holders;
    for (const auto& mixins : mixed_into({lookup_.file_, owner}, false)) {
        for (const auto row : mixins.rows) {
            const auto base = rec(mixins.file).base(row);
            auto& on = built_on(base.name);
            anything = anything || on.anything ||
                       weigh_constants(on.constants, base, mixins.file, holders);
            if (std::ranges::find(called, &on) == called.end()) {
                called.push_back(&on);
                holders.insert(holders.end(), on.holders.begin(), on.holders.end());
            }
        }
    }
    anything = anything || std::ranges::any_of(holders, [&](Sid holder) {
                   return holder == self_.def_qname[owner] ||
                          std::ranges::any_of(called, [&](const RubyBuiltOn* on) {
                              return on->qnames.contains(holder);
                          });
               });
    return known->second;
}

bool RubyLookup::any_may_hold(std::uint32_t owner, std::string_view name) {
    const auto sid = lookup_.consult(name);
    const auto [held, first] = ws_.ruby_held.try_emplace({self_.family, sid}, false);
    if (first) {
        held->second = std::ranges::any_of(ws_.names.by_name(sid), [&](const NameEntry& e) {
            ++ws_.candidates_examined;
            return e.family == self_.family && accepts(RefContext::constant, e.kind) &&
                   rec(e.ref.file).surface().defs.parent[e.ref.def] != extract::kNone;
        });
    }
    if (!held->second) {
        return false; // no class of the workspace has a constant called so
    }
    const auto has = [&](SymRef cls) {
        return !lookup_.direct_members(cls, name, RefContext::constant, false).empty();
    };
    const auto& [called, anything] = bases_of(owner);
    return anything || has({lookup_.file_, owner}) ||
           std::ranges::any_of(called, [&](RubyBuiltOn* on) {
               const auto [known, fresh] = on->holds.try_emplace(sid, false);
               if (fresh) {
                   known->second = std::ranges::any_of(on->classes, has);
               }
               return known->second;
           });
}

} // namespace ulsp::analysis::resolve
