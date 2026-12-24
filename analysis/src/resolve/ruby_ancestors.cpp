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

void RubyLookup::mix_in(FileId file, std::span<const BaseRow> rows, const RubyAncestors& above,
                        RubyAncestors& order, int depth) {
    const auto& record = rec(file);
    Lookup there(ws_, file, record.surface(), lookup_.consulted_, lookup_.stems_);
    std::size_t origin = 0; // where the class itself is: what it prepends stands before
    const auto add = [&](BaseRow row) {
        const auto written = record.base(row);
        const bool before = written.mixin == Mixin::prepended;
        const auto module = there.proven_base(row);
        auto at = static_cast<std::ptrdiff_t>(before ? 0 : origin + 1);
        // A module comes with what it prepends and includes; one there already keeps its
        // place, and what follows it comes after it.
        for (auto each : module ? ancestors(*module, depth + 1) : RubyAncestors{RubyAncestor{}}) {
            each.maybe = each.maybe || written.guarded;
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
    const auto& record = rec(owner.file);
    RubyAncestors above;
    std::vector<BaseRow> mixed_in;
    for (const auto row : record.bases.find(owner.def)) {
        if (record.base(row).mixin != Mixin::none) {
            mixed_in.push_back(row);
            continue;
        }
        Lookup there(ws_, owner.file, record.surface(), lookup_.consulted_, lookup_.stems_);
        const auto base = there.proven_base(row).value_or(owner);
        above = base == owner ? RubyAncestors{RubyAncestor{}} : ancestors(base, depth + 1);
    }
    RubyAncestors order{RubyAncestor{owner}};
    mix_in(owner.file, mixed_in, above, order, depth);
    order.insert(order.end(), above.begin(), above.end());
    return order_[key] = std::move(order);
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
        out.found.insert(out.found.end(), found.begin(), found.end());
        if (!each.maybe) {
            out.sure = true;
            break;
        }
    }
    return out;
}

// A class method's `super`: a module its class extends, then the superclass's own class
// methods and what that extends.
void RubyLookup::class_super(SymRef owner, std::string_view name, Answer& out) {
    const auto take = [&](std::span<const RubyAncestor> order) {
        auto got = first(order, name, RefContext::call, true);
        out.found.insert(out.found.end(), got.found.begin(), got.found.end());
        out.doubt = out.doubt || got.doubt;
        out.sure = got.sure;
    };
    for (int depth = 0; depth <= kMaxDepth && !out.sure; ++depth) {
        const auto& record = rec(owner.file);
        RubyAncestors order{RubyAncestor{owner}};
        mix_in(owner.file, record.extends.find(owner.def), {}, order);
        take(std::span(order).subspan(1));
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
        take(std::vector{RubyAncestor{owner}});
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
        class_super(owner, name, all);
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

Outcome RubyLookup::overridden(SymRef owner, std::string_view name, bool on_class) {
    if (on_class) {
        return super_call(owner, name, true);
    }
    const auto& order = ancestors(owner);
    const auto at = std::ranges::find(order, owner, &RubyAncestor::ref);
    for (auto each = at; each != order.end(); ++each) {
        if (each == at || !each->known()) {
            continue;
        }
        auto found = lookup_.direct_members(each->ref, name, RefContext::call, false);
        std::erase_if(found, [&](SymRef m) { return rec(m.file).is_static(m.def); });
        if (!found.empty()) {
            auto o = Outcome::of(std::move(found), graph::Provenance::resolved);
            if (each->maybe) {
                o.demote(); // `include M if x`
            }
            return o;
        }
    }
    return {};
}

} // namespace ulsp::analysis::resolve
