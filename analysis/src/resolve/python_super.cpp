#include "python_super.hpp"

#include "asked.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <optional>
#include <set>
#include <span>

namespace ulsp::analysis::resolve {
namespace {

/// Far past a real class, both.
constexpr std::size_t kMostAncestors = 512;
constexpr std::size_t kMostSubclasses = 256;

bool here(SymRef cls) {
    return cls.def != extract::kNone;
}

/// Python's merge of the orders of a class's bases: the first class that no order still has
/// behind another. Empty when there is none, which Python refuses to define.
std::optional<std::vector<SymRef>> merged(const std::vector<std::vector<SymRef>>& orders,
                                          WorkCount& work) {
    std::vector<std::span<const SymRef>> left(orders.begin(), orders.end());
    std::vector<SymRef> out;
    for (;;) {
        std::erase_if(left, [](std::span<const SymRef> each) { return each.empty(); });
        if (left.empty()) {
            return out;
        }
        const auto free = [&](std::span<const SymRef> each) {
            work.step();
            return !here(each.front()) || std::ranges::none_of(left, [&](const auto& other) {
                const auto behind = other.subspan(1);
                return std::ranges::find(behind, each.front()) != behind.end();
            });
        };
        const auto first = std::ranges::find_if(left, free);
        if (first == left.end() || out.size() == kMostAncestors) {
            return std::nullopt;
        }
        const auto cls = first->front();
        out.push_back(cls);
        if (!here(cls)) {
            *first = first->subspan(1); // which class another unknown one is, nobody can say
            continue;
        }
        for (auto& each : left) {
            each = each.front() == cls ? each.subspan(1) : each;
        }
    }
}

} // namespace

PythonSuper::PythonSuper(Lookup& lookup) : lookup_(lookup), ws_(lookup.ws_) {}

const PythonSuper::Order& PythonSuper::order(SymRef cls) {
    // What a class among its own bases is told: Python runs no such program.
    const auto [at, fresh] =
        orders_.try_emplace({cls.file, cls.def}, Order{.classes = {cls, SymRef{}}, .sure = false});
    if (fresh) {
        const OpenClass open(ws_.classes_open);
        if (!open.too_deep()) {
            at->second = linearized(cls);
        }
    }
    return at->second;
}

PythonSuper::Order PythonSuper::linearized(SymRef cls) {
    const auto& record = lookup_.rec(cls.file);
    const auto& facts = record.surface();
    Lookup there(ws_, cls.file, facts, lookup_.consulted_, lookup_.stems_);
    std::vector<std::vector<SymRef>> orders;
    std::vector<SymRef> written;
    bool outside = true; // a base that is not here is another project's: none of its is
    bool sure = true;
    for (const auto row : record.bases.find(cls.def)) {
        if (const auto base = there.proven_base(row); base && *base != cls) {
            const auto& above = order(*base);
            orders.push_back(above.classes);
            written.push_back(*base);
            sure = sure && above.sure;
            continue;
        }
        const auto ref = record.base(row);
        if (ref.receiver.empty() && ref.name == "object") {
            continue; // the last of every order, and it has nothing of a project's
        }
        there.at_ = ref.begin;
        const auto bound = there.consult(ref.receiver.empty() ? ref.name : ref.receiver);
        const bool builtin = record.by_name.find(bound).empty() &&
                             record.imports_by_name.find(bound).empty() &&
                             record.wildcard_imports.empty();
        outside = outside && (builtin || there.external_type(ws_.strings.str(bound), cls.def));
        orders.push_back({SymRef{}});
        written.push_back(SymRef{});
    }
    // One base: what comes after the class is that one's order, whatever it is.
    sure = sure && (outside || written.size() < 2);
    if (written.size() > 1) {
        orders.push_back(written);
    }
    const auto rest = merged(orders, ws_.candidates_examined);
    if (!rest) {
        return {.classes = {cls, SymRef{}}, .sure = false};
    }
    Order out{.classes = {cls}, .sure = sure};
    out.classes.insert(out.classes.end(), rest->begin(), rest->end());
    return out;
}

const std::vector<SymRef>& PythonSuper::named_bases(SymRef cls) {
    const auto [at, fresh] = named_bases_.try_emplace({cls.file, cls.def});
    auto& out = at->second;
    if (!fresh) {
        return out;
    }
    const auto& record = lookup_.rec(cls.file);
    const auto& facts = record.surface();
    Lookup there(ws_, cls.file, facts, lookup_.consulted_, lookup_.stems_);
    for (const auto row : record.bases.find(cls.def)) {
        const auto ref = record.base(row);
        const auto around =
            ref.enclosing == extract::kNone ? ref.enclosing : facts.defs.parent[ref.enclosing];
        there.at_ = ref.begin;
        const auto base = ref.receiver.empty()
                              ? there.by_name(ref.name, extract::RefContext::inherit, ref.enclosing)
                              : there.member(ref.receiver, false, ref.name,
                                             extract::RefContext::inherit, around, {});
        for (const auto target : base.targets) {
            if (here(target) &&
                extract::names_type(lookup_.rec(target.file).surface().defs.kind[target.def]) &&
                std::ranges::find(out, target) == out.end()) {
                out.push_back(target);
            }
        }
    }
    return out;
}

const std::vector<std::uint32_t>& PythonSuper::methods(SymRef cls) {
    const auto [at, fresh] = methods_.try_emplace({cls.file, cls.def});
    if (fresh) {
        const auto& defs = lookup_.rec(cls.file).surface().defs;
        const auto end = defs.range[cls.def].bytes.end;
        for (auto d = cls.def + 1; d < defs.size() && defs.range[d].bytes.begin < end; ++d) {
            if (defs.parent[d] == cls.def && extract::callable(defs.kind[d])) {
                at->second.push_back(d);
            }
        }
    }
    return at->second;
}

const PythonSuper::Selves& PythonSuper::selves(SymRef cls) {
    const auto [at, fresh] = selves_.try_emplace({cls.file, cls.def});
    auto& out = at->second;
    if (!fresh) {
        return out;
    }
    out.classes.push_back(cls);
    std::vector<SymRef> open{cls};
    std::set<Key> seen{{cls.file, cls.def}};
    for (std::size_t i = 0; i < open.size(); ++i) {
        const auto above = open[i];
        const auto& facts = lookup_.rec(above.file).surface();
        const auto name = lookup_.consult(facts.str(facts.defs.name[above.def]));
        const auto uses = ws_.included(lookup_.self_.family, name);
        if (uses.size() > kMostSubclasses || open.size() > kMostSubclasses) {
            out.every = false;
            return out;
        }
        for (const auto& use : uses) {
            const auto& there = lookup_.rec(use.file);
            const SymRef below{use.file, there.base(use.base).enclosing};
            if (!here(below) || seen.contains({below.file, below.def})) {
                continue;
            }
            Lookup in(ws_, use.file, there.surface(), lookup_.consulted_, lookup_.stems_);
            if (in.proven_base(use.base) != above) {
                continue;
            }
            seen.emplace(below.file, below.def);
            open.push_back(below);
            if (there.bases.find(below.def).size() > 1) { // else its order is its base's
                out.classes.push_back(below);
            }
        }
    }
    return out;
}

Outcome PythonSuper::next(SymRef owner, std::string_view name, extract::RefContext context) {
    lookup_.consult(name);
    const auto& of = selves(owner);
    std::vector<SymRef> found;
    bool sure = of.every;
    for (const auto self : of.classes) {
        const auto& asked = order(self);
        const auto at = std::ranges::find(asked.classes, owner);
        bool answered = false;
        bool unseen = false;
        for (auto cls = at; cls != asked.classes.end() && !answered; ++cls) {
            if (cls == at) {
                continue;
            }
            if (!here(*cls)) {
                unseen = true; // it may have it, and comes before what does
                continue;
            }
            const auto members = lookup_.direct_members(*cls, name, context, false);
            answered = !members.empty();
            found.insert(found.end(), members.begin(), members.end());
        }
        sure = sure && asked.sure && answered && !unseen;
    }
    std::ranges::sort(found, {}, [](SymRef s) { return std::pair(s.file, s.def); });
    const auto twice = std::ranges::unique(found);
    found.erase(twice.begin(), twice.end());
    auto o = Outcome::of(std::move(found), graph::Provenance::resolved);
    if (!sure && o.certain()) {
        o.demote();
    }
    return o;
}

} // namespace ulsp::analysis::resolve
