// The order Ruby asks for a method in: what a class prepends, the class, what it includes,
// then its superclass's. One list per class, built as `include` and `prepend` build it, so
// a method call, `super` and an `extend` read the same one.
#include "lookup.hpp"
#include "ruby_lookup.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::Mixin;
using extract::RefContext;

namespace {

/// Far past a real class, both: what comes after them may have anything.
constexpr std::size_t kMaxAncestors = 512;
constexpr int kMaxDepth = 64; // superclasses of superclasses, modules in modules

/// `e` is in [first, last) already: surely, or as unsurely as `e`.
template <class It>
It held(It first, It last, const RubyAncestor& e) {
    return std::find_if(first, last, [&](const RubyAncestor& each) {
        return each.ref == e.ref && (e.maybe || !each.maybe);
    });
}

} // namespace

std::vector<RubyLookup::Mixins> RubyLookup::mixed_into(SymRef owner, bool singleton) {
    const auto& record = rec(owner.file);
    const auto qname = record.def_qname[owner.def];
    const auto name = lookup_.consult(record.surface().str(record.surface().defs.name[owner.def]));
    std::vector<Mixins> out{Mixins{.file = owner.file, .rows = {}}};
    for (const auto& [file, row] : ws_.mixed_into(name)) {
        ++ws_.candidates_examined;
        const auto& there = rec(file);
        const auto base = there.base(row);
        if (there.family != self_.family || extract::of_singleton_class(base.mixin) != singleton ||
            unseen_test(file)) {
            continue;
        }
        bool same = false;
        if (!base.into.empty()) {
            const auto whole = ws_.strings.str(qname);
            const auto path = base.into.substr(base.into.starts_with("::") ? 2 : 0);
            same = whole.ends_with(path) &&
                   (whole.size() == path.size() || whole[whole.size() - path.size() - 1] == ':');
        } else {
            const auto body =
                singleton ? definition_at(there.surface(), base.begin) : base.enclosing;
            same = there.def_qname[body] == qname;
        }
        if (same) {
            const auto at = std::ranges::find(out, file, &Mixins::file);
            (at == out.end() ? out.emplace_back(Mixins{.file = file, .rows = {}}) : *at)
                .rows.push_back(row);
        }
    }
    // Its own file, then the others by what they are called, as in_own_order.
    std::ranges::sort(out.begin() + 1, out.end(), {},
                      [&](const Mixins& each) { return ws_.files.path(each.file); });
    return out;
}

bool RubyLookup::prepended(SymRef owner, bool singleton) {
    const auto key = std::uint64_t{owner.file} << 32U | owner.def;
    const auto [known, fresh] = prepended_.try_emplace({key, singleton}, false);
    if (fresh) {
        known->second = std::ranges::any_of(mixed_into(owner, singleton), [&](const Mixins& m) {
            return std::ranges::any_of(m.rows, [&](BaseRow row) {
                const auto mixin = rec(m.file).base(row).mixin;
                return mixin == Mixin::prepended || mixin == Mixin::extended_first;
            });
        });
    }
    return known->second;
}

void RubyLookup::mix_in(SymRef self, const Mixins& mixins, const RubyAncestors& above,
                        RubyAncestors& order, int depth) {
    const auto& record = rec(mixins.file);
    const auto& rows = mixins.rows;
    Lookup there(ws_, mixins.file, record.surface(), lookup_.consulted_, lookup_.stems_);
    // Where the class itself is: what it prepends stands before.
    auto origin = static_cast<std::size_t>(std::ranges::find(order, self, &RubyAncestor::ref) -
                                           order.begin());
    const auto add = [&](BaseRow row) {
        const auto written = record.base(row);
        const bool before =
            written.mixin == Mixin::prepended || written.mixin == Mixin::extended_first;
        const bool maybe = written.guarded || !written.into.empty() || mixins.file != self.file;
        const auto module = there.proven_base(row);
        auto at = static_cast<std::ptrdiff_t>(before ? 0 : origin + 1);
        // A module comes with what it prepends and includes; one there already keeps its
        // place, and what follows it comes after it.
        for (auto each : module ? ancestors(*module, depth + 1) : RubyAncestors{RubyAncestor{}}) {
            each.maybe = each.maybe || maybe;
            const auto first =
                order.begin() + (before ? 0 : static_cast<std::ptrdiff_t>(origin) + 1);
            const auto last =
                before ? order.begin() + static_cast<std::ptrdiff_t>(origin) : order.end();
            if (each.known()) {
                if (const auto same = held(first, last, each); same != last) {
                    at = same - order.begin() + 1;
                    continue;
                }
                if (!before && held(above.begin(), above.end(), each) != above.end()) {
                    continue; // the superclass has it
                }
            }
            order.insert(order.begin() + at, each);
            ++at;
            origin += before ? 1 : 0;
        }
    };
    for (std::size_t from = 0; from < rows.size();) {
        // `include A, B` is `include B`, then `include A`.
        auto to = from;
        while (to + 1 < rows.size() && record.base(rows[to]).listed) {
            ++to;
        }
        for (auto k = to + 1; k-- > from;) {
            add(rows[k]);
        }
        from = to + 1;
        if (order.size() > kMaxAncestors) {
            order.push_back({}); // never a class of a person's; its rest is not read
            return;
        }
    }
}

const RubyAncestors& RubyLookup::ancestors(SymRef owner, int depth) {
    const auto key = std::uint64_t{owner.file} << 32U | owner.def;
    if (const auto known = order_.find(key); known != order_.end()) {
        return known->second;
    }
    if (depth > kMaxDepth) {
        return order_[key] = {RubyAncestor{owner}, RubyAncestor{}};
    }
    // Told to one that asks for its own while they are read: Ruby runs no such program.
    order_[key] = {RubyAncestor{owner}, RubyAncestor{}};
    RubyAncestors above;
    auto bodies = mixed_into(owner, false);
    for (auto& body : bodies) {
        const auto& record = rec(body.file);
        // The superclass is said once, or by every body alike.
        for (const auto row : body.rows) {
            if (!above.empty() || record.base(row).mixin != Mixin::none) {
                continue;
            }
            Lookup there(ws_, body.file, record.surface(), lookup_.consulted_, lookup_.stems_);
            const auto base = there.proven_base(row).value_or(owner);
            above = base == owner ? RubyAncestors{RubyAncestor{}} : ancestors(base, depth + 1);
            for (auto& each : above) {
                each.maybe = each.maybe || body.file != owner.file;
            }
        }
        std::erase_if(body.rows,
                      [&](BaseRow row) { return record.base(row).mixin == Mixin::none; });
    }
    RubyAncestors order{RubyAncestor{owner}};
    for (const auto& body : bodies) {
        mix_in(owner, body, above, order, depth);
    }
    order.insert(order.end(), above.begin(), above.end());
    return order_[key] = std::move(order);
}

RubyAncestors RubyLookup::singleton_order(SymRef owner) {
    RubyAncestors order{RubyAncestor{owner}};
    for (const auto& body : mixed_into(owner, true)) {
        mix_in(owner, body, {}, order);
    }
    return order;
}

std::vector<SymRef> RubyLookup::opened_again(SymRef owner, std::string_view name,
                                             RefContext context) {
    std::vector<SymRef> found;
    if (context != RefContext::call) {
        return found; // of a constant that is a question of what is loaded first
    }
    std::string q(ws_.strings.str(rec(owner.file).def_qname[owner.def]));
    q += self_.sep;
    q += name;
    const auto qsid = ws_.strings.find(q);
    for (const auto& e : qsid ? ws_.names.by_qname(*qsid) : std::span<const NameEntry>{}) {
        ++ws_.candidates_examined;
        if (e.ref.file != owner.file && e.family == self_.family && e.kind == DefKind::method &&
            !unseen_test(e.ref.file)) {
            found.push_back(e.ref);
        }
    }
    return found;
}

RubyLookup::Answer RubyLookup::first(std::span<const RubyAncestor> order, std::string_view name,
                                     RefContext context, std::optional<bool> on_class) {
    Answer out;
    for (const auto& each : order) {
        if (!each.known()) {
            out.unseen = out.unseen || !each.maybe;
            out.doubt = true; // it may have it, and stand before what does
            continue;
        }
        const auto& there = rec(each.ref.file);
        auto found = lookup_.direct_members(each.ref, name, context, false);
        const bool again = found.empty();
        if (again) {
            found = opened_again(each.ref, name, context);
        }
        const bool module = there.surface().defs.kind[each.ref.def] == DefKind::module;
        const auto of_class = [&](SymRef m) { return rec(m.file).is_static(m.def); };
        if (on_class && !module) {
            std::erase_if(found, [&](SymRef m) { return of_class(m) != *on_class; });
        }
        if (found.empty()) {
            continue;
        }
        // `include` brings no `def self.store`; one `module_function` exposes it does,
        // and the facts say the same of both.
        out.doubt = out.doubt || each.maybe || (module && std::ranges::any_of(found, of_class));
        out.again = again && (out.found.empty() || out.again);
        out.doubt = out.doubt || again; // another program's class may have that name
        out.found.insert(out.found.end(), found.begin(), found.end());
        if (!each.maybe && !again) {
            out.sure = true;
            break;
        }
    }
    return out;
}

// What a class method is looked for in: what the class prepends to its singleton class, its
// own class methods, the modules it extends, then the same of its superclass.
void RubyLookup::class_methods(SymRef owner, std::string_view name, bool itself, Answer& out) {
    for (int depth = 0; depth <= kMaxDepth && !out.sure; ++depth) {
        const auto order = singleton_order(owner);
        const auto at = std::ranges::find(order, owner, &RubyAncestor::ref) - order.begin();
        const auto got = first(
            std::span(order).subspan(itself || depth > 0 ? 0 : static_cast<std::size_t>(at) + 1),
            name, RefContext::call, true);
        out.again = got.found.empty() ? out.again : got.again && out.found.empty();
        out.found.insert(out.found.end(), got.found.begin(), got.found.end());
        out.doubt = out.doubt || got.doubt;
        out.sure = got.sure;
        const auto& record = rec(owner.file);
        const auto bases = record.bases.find(owner.def);
        const auto base = std::ranges::find_if(
            bases, [&](BaseRow row) { return record.base(row).mixin == Mixin::none; });
        if (out.sure || base == bases.end()) {
            return;
        }
        Lookup there(ws_, owner.file, record.surface(), lookup_.consulted_, lookup_.stems_);
        const auto above = there.proven_base(*base);
        if (!above) {
            out.doubt = true;
            return;
        }
        owner = *above;
    }
}

// What comes after the class or module the method is written in. A class's ancestors are
// the same whatever is made of it; a module's are those of what includes it.
Outcome RubyLookup::super_call(SymRef owner, std::string_view name, bool on_class) {
    lookup_.consult(name);
    Answer all;
    const auto after = [&](SymRef self) {
        const auto& order = ancestors(self);
        const auto at = std::ranges::find(order, owner, &RubyAncestor::ref);
        return at == order.end() ? Answer{}
                                 : first(std::span(order).subspan(
                                             static_cast<std::size_t>(at - order.begin()) + 1),
                                         name, RefContext::call, false);
    };
    if (on_class) {
        class_methods(owner, name, false, all);
    } else if (rec(owner.file).surface().defs.kind[owner.def] != DefKind::module) {
        all = after(owner);
    } else {
        // Modules that include it have an order of their own: the classes at the end count.
        std::vector<SymRef> selves{owner};
        for (std::size_t i = 0; i < selves.size() && selves.size() <= kCandidateCap; ++i) {
            const auto self = selves[i];
            if (rec(self.file).surface().defs.kind[self.def] == DefKind::module) {
                std::vector<SymRef> includers;
                all.doubt = !includers_of(self, includers) || all.doubt;
                std::ranges::copy_if(includers, std::back_inserter(selves), [&](SymRef each) {
                    return std::ranges::find(selves, each) == selves.end();
                });
                continue;
            }
            auto got = after(self);
            all.found.insert(all.found.end(), got.found.begin(), got.found.end());
            all.doubt = all.doubt || got.doubt || !got.sure;
        }
        all.doubt = all.doubt || selves.size() > kCandidateCap;
    }
    std::ranges::sort(all.found, {}, [](SymRef s) { return std::pair(s.file, s.def); });
    const auto twice = std::ranges::unique(all.found);
    all.found.erase(twice.begin(), twice.end());
    auto o = Outcome::of(std::move(all.found), graph::Provenance::resolved);
    if (all.doubt && o.certain()) {
        o.demote();
    }
    return o; // none: a method of a class that is not here, never any other of the name
}

std::vector<std::pair<SymRef, bool>> RubyLookup::overridden(SymRef owner, std::string_view name,
                                                            bool on_class) {
    std::vector<std::pair<SymRef, bool>> out;
    if (on_class) {
        const auto o = super_call(owner, name, true);
        std::ranges::transform(o.targets, std::back_inserter(out),
                               [&](SymRef m) { return std::pair(m, o.certain()); });
        return out;
    }
    const auto& order = ancestors(owner);
    const auto at = std::ranges::find(order, owner, &RubyAncestor::ref);
    for (auto each = at; each != order.end(); ++each) {
        if (each == at || !each->known()) {
            continue;
        }
        auto found = lookup_.direct_members(each->ref, name, RefContext::call, false);
        const bool again = found.empty();
        if (again) {
            found = opened_again(each->ref, name, RefContext::call);
        }
        std::erase_if(found, [&](SymRef m) { return rec(m.file).is_static(m.def); });
        // `include M if x`, a body in another file: it may not be there, and what is behind
        // it is overridden with it or without.
        const bool sure = !each->maybe && !again;
        std::ranges::transform(found, std::back_inserter(out),
                               [&](SymRef m) { return std::pair(m, sure); });
        if (sure && !found.empty()) {
            break;
        }
    }
    return out;
}

} // namespace ulsp::analysis::resolve
