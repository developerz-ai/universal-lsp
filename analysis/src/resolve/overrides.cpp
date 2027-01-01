#include "overrides.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/parse/time_limit.hpp"
#include "asked.hpp"
#include "imports.hpp"
#include "overloads.hpp"
#include "ruby_lookup.hpp"
#include "wrappers.hpp"

#include <algorithm>
#include <optional>
#include <set>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::kNone;
using graph::Provenance;
namespace modifier = extract::modifier;

namespace {

/// Methods one overrides. Nobody writes more; a generated file might.
constexpr std::size_t kMostOverridden = 64;

} // namespace

void Overrides::add() {
    const auto& defs = facts_.defs;
    lookup_.at_ = kNone; // of no reference
    const bool by_type =
        self_.language == "rust" || self_.language == "go" || self_.language == "elixir";
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        parse::TimeLimit::check();
        if (self_.language == "rust") {
            rust(d);
        } else if (self_.language == "go") {
            go(d);
        } else if (self_.language == "elixir") {
            elixir(d);
        } else if (self_.language == "kotlin") {
            expected(d);
        }
        if (rule_.objects && !facts_.receiver_of(d).empty() &&
            extract::given_to(facts_, d).empty()) {
            object(d);
            continue;
        }
        if (makes_accessor(self_, d)) { // one is named after the other
            if (const auto written = written_accessor(d)) {
                edge(*written, {file_, d}, true);
            }
        }
        if (by_type || !may_override(d) || self_.is_quoted(d)) {
            continue;
        }
        auto cls = SymRef{file_, defs.parent[d]};
        if (cls.def == kNone) { // written in an extension of the class
            const auto owner = lookup_.owner_of(d);
            if (!owner) {
                continue;
            }
            cls = *owner;
        }
        if (self_.language == "ruby") {
            ruby(cls, d);
            continue;
        }
        const auto name = self_.def_name[d];
        if (rec(cls.file).bases.find(cls.def).empty()) {
            if (self_.language != "csharp") {
                continue; // it overrides nothing
            }
            const auto qname = rec(cls.file).def_qname[cls.def];
            lookup_.consulted_.insert(qname);
            if (ws_.names.by_qname(qname).size() < 2) {
                continue; // no other part of it names a base either
            }
        }
        if (defs.parent[d] == kNone) {
            of_name(cls, name, {d});
        } else if (first(d)) {
            auto own = members(cls, name);
            std::erase_if(own, [&](std::uint32_t each) { return !may_override(each); });
            of_name(cls, name, std::move(own));
        }
    }
    if (self_.language == "ruby" || self_.language == "php") {
        of_mixins();
    }
}

bool Overrides::first(std::uint32_t def) const {
    const auto& defs = facts_.defs;
    const auto rows = self_.by_name.find(self_.def_name[def]);
    const auto before = std::ranges::find_if(
        std::ranges::upper_bound(rows, defs.parent[def]), rows.end(), [&](std::uint32_t row) {
            return defs.parent[row] == defs.parent[def] && may_override(row);
        });
    return before != rows.end() && *before == def;
}

const Overrides::Bases& Overrides::bases(SymRef cls) {
    const auto [at, fresh] = bases_.try_emplace({cls.file, cls.def});
    auto& out = at->second;
    if (!fresh) {
        return out;
    }
    const auto& record = rec(cls.file);
    Lookup there(ws_, cls.file, record.surface(), lookup_.consulted_, lookup_.stems_);
    for (const auto row : record.bases.find(cls.def)) {
        const auto base = there.proven_base(row);
        if (base && *base != cls) {
            out.classes.push_back(*base);
            continue;
        }
        out.every = false;
        if (record.language == "csharp") {
            // `partial class Base` in several places: one class, or one of each project.
            const auto written = record.base(row);
            there.at_ = written.begin;
            const auto possible = there.csharp_type_lookup(written.csharp_identity,
                                                           extract::RefContext::inherit, cls.def);
            out.parts.insert(out.parts.end(), possible.targets.begin(), possible.targets.end());
        }
    }
    return out;
}

std::vector<std::uint32_t> Overrides::members(SymRef cls, Sid name) const {
    const auto& record = rec(cls.file);
    const auto& defs = record.surface().defs;
    const auto rows = record.by_name.find(name);
    std::vector<std::uint32_t> out;
    const auto end = defs.range[cls.def].bytes.end;
    // In document order: what is written in a class stands behind it, before the next.
    for (auto row = std::ranges::upper_bound(rows, cls.def);
         row != rows.end() && defs.range[*row].bytes.begin < end; ++row) {
        ws_.candidates_examined.step();
        if (defs.parent[*row] == cls.def) {
            out.push_back(*row);
        }
    }
    return out;
}

void Overrides::of_name(SymRef cls, Sid name, std::vector<std::uint32_t> own) {
    lookup_.consulted_.insert(name);
    of_properties(cls, name, own);
    if (ws_.names.by_name(name).size() <= own.size() || own.size() > kMostOverloads) {
        return; // nothing else is called that
    }
    Asking asking{.cls = cls, .name = name, .own = std::move(own), .asked = {}, .found = {}};
    const auto all = ~std::uint64_t{0} >> (kMostOverloads - asking.own.size());
    above(asking, cls, all);
    if (self_.language == "csharp") {
        // Another part of this `partial` class can name the base.
        const auto& record = rec(cls.file);
        const auto qname = record.def_qname[cls.def];
        lookup_.consulted_.insert(qname);
        lookup_.consulted_.insert(record.def_name[cls.def]);
        for (const auto& e : ws_.names.by_qname(qname)) {
            ws_.candidates_examined.step();
            if (e.ref != cls && e.family == record.family &&
                e.kind == record.surface().defs.kind[cls.def] &&
                detail::parts_of_one(ws_, cls, e.ref)) {
                asking.guess = true;
                asking.closed = false;
                above(asking, e.ref, all);
            }
        }
    }
    settle(asking);
}

void Overrides::above(Asking& asking, SymRef cls, std::uint64_t own) {
    const OpenClass open(ws_.classes_open);
    if (open.too_deep()) {
        asking.closed = false;
        return;
    }
    const auto& up = bases(cls);
    asking.closed = asking.closed && up.every;
    for (const auto base : up.classes) {
        ask(asking, base, own);
    }
    const auto guess = std::exchange(asking.guess, asking.guess || !up.parts.empty());
    for (const auto part : up.parts) {
        ask(asking, part, own);
    }
    asking.guess = guess;
}

void Overrides::ask(Asking& asking, SymRef base, std::uint64_t own) {
    ws_.candidates_examined.step(); // a class asked
    if (rule_.protocols && rec(base.file).surface().defs.kind[base.def] != DefKind::interface) {
        // Without the word `override` a method hides its base class's. Nor does it answer
        // for the interfaces that class names: only for those its own class does.
        for (std::size_t i = 0; i < asking.own.size(); ++i) {
            const bool marked = (facts_.defs.modifiers[asking.own[i]] & modifier::override_) != 0;
            own &= marked ? ~std::uint64_t{0} : ~(std::uint64_t{1} << i);
        }
    }
    auto& asked = asking.asked[{base.file, base.def}];
    const auto fresh = own & ~asked;
    asked |= fresh;
    if (fresh == 0) {
        return;
    }
    if (const auto left = fresh & ~at(asking, base, fresh); left != 0) {
        above(asking, base, left);
    }
}

/// What `base` itself has for the methods `own`; those that need no other above it.
std::uint64_t Overrides::at(Asking& asking, SymRef base, std::uint64_t own) {
    std::vector<Match> maybe;
    std::uint64_t sure = 0;
    std::uint64_t answered = 0;
    for (const auto row : members(base, asking.name)) {
        const SymRef there{base.file, row};
        const auto first = maybe.size();
        bool taken = false;
        for (std::uint32_t i = 0; i < asking.own.size(); ++i) {
            const auto bit = std::uint64_t{1} << i;
            const SymRef mine{file_, asking.own[i]};
            if ((own & bit) == 0 ||
                !(asking.of ? accesses(there) : may_be_overridden(mine, there))) {
                continue;
            }
            auto alike = asking.of ? Tri::yes : same(mine, there);
            if (self_.language == "cpp" && alike != Tri::no) {
                const auto called = virtually(there);
                if (alike == Tri::yes && called == Tri::no) {
                    sure |= bit; // nor is one above it, or this one was
                    continue;
                }
                alike = tri_min(alike, called);
            }
            answered |= alike == Tri::no ? 0 : bit;
            if (alike == Tri::yes && !asking.guess) {
                asking.found.push_back({i, there, Tri::yes});
                sure |= bit;
                taken = true;
            } else if (alike != Tri::no) {
                maybe.push_back({i, there, Tri::maybe});
            }
        }
        if (taken) { // one method overrides it: no other of the class does
            maybe.resize(first);
        }
    }
    for (const auto& each : maybe) {
        if ((sure & (std::uint64_t{1} << each.own)) == 0) {
            asking.found.push_back(each);
        }
    }
    return rule_.by == OverrideRule::By::signature ? sure : answered;
}

Tri Overrides::virtually(SymRef method) {
    const auto& record = rec(method.file);
    const auto& facts = record.surface();
    if ((facts.defs.modifiers[method.def] & (modifier::virtual_ | modifier::override_)) != 0) {
        return Tri::yes;
    }
    // `void step(int)`, with no word: virtual where the one of a base is.
    const auto [known, fresh] = virtual_.try_emplace({method.file, method.def}, Tri::no);
    if (!fresh) {
        return known->second;
    }
    const OpenClass open(ws_.classes_open);
    if (open.too_deep()) {
        return known->second = Tri::maybe;
    }
    auto out = Tri::no;
    std::set<Key> seen;
    const SymRef cls{method.file, facts.defs.parent[method.def]};
    const auto overloads = members(cls, record.def_name[method.def]);
    std::vector<SymRef> above{cls};
    for (std::size_t i = 0; i < above.size(); ++i) {
        const auto& ways = bases(above[i]);
        out = ways.every ? out : tri_max(out, Tri::maybe); // one that is not here may say it
        for (const auto base : ways.classes) {
            if (!seen.insert({base.file, base.def}).second) {
                continue;
            }
            ws_.candidates_examined.step(); // a class asked
            const auto& there = rec(base.file);
            bool has = false;
            for (const auto row : members(base, record.def_name[method.def])) {
                if (!extract::callable(there.surface().defs.kind[row]) || there.is_static(row)) {
                    continue;
                }
                const auto alike = cpp_same_parameters(facts, method.def, there.surface(), row);
                has = has || alike == Tri::yes;
                // One of a type spelled otherwise, but where an overload is that one.
                if (alike == Tri::yes ||
                    (alike == Tri::maybe && std::ranges::none_of(overloads, [&](auto other) {
                         return cpp_same_parameters(facts, other, there.surface(), row) == Tri::yes;
                     }))) {
                    out = tri_max(out, tri_min(alike, virtually({base.file, row})));
                }
            }
            if (!has) {
                above.push_back(base);
            }
        }
    }
    return known->second = out;
}

void Overrides::settle(const Asking& asking) {
    std::vector<std::uint32_t> given(asking.own.size());
    for (const auto& each : asking.found) {
        if (++given[each.own] > kMostOverridden) {
            continue;
        }
        bool sure = each.same == Tri::yes;
        // `override` says there is one. Where every base is known and one method can be it,
        // it is that one, whatever the base calls its type parameter.
        if (!sure && asking.closed &&
            (facts_.defs.modifiers[asking.own[each.own]] & modifier::override_) != 0) {
            sure = std::ranges::count_if(asking.found, [&](const Match& other) {
                       return other.own == each.own || other.overridden == each.overridden;
                   }) == 1;
        }
        edge(asking.own[each.own], each.overridden, sure);
    }
}

void Overrides::ruby(SymRef cls, std::uint32_t def) {
    lookup_.consulted_.insert(self_.def_name[def]);
    if (ws_.names.by_name(self_.def_name[def]).size() < 2) {
        return;
    }
    for (const auto& [to, sure] :
         lookup_.ruby().overridden(cls, facts_.str(facts_.defs.name[def]), self_.is_static(def))) {
        edge(def, to, sure);
    }
}

void Overrides::rust(std::uint32_t def) {
    const auto trait = facts_.receiver_of(def);
    const auto kind = facts_.defs.kind[def];
    if (trait.empty() || kind == DefKind::module) {
        return; // no `impl` of one: a module's is the file its `#[path]` names
    }
    lookup_.consulted_.insert(self_.def_name[def]);
    if (ws_.names.by_name(self_.def_name[def]).size() < 2) {
        return;
    }
    const auto cut = trait.rfind("::");
    lookup_.at_ = facts_.defs.range[def].bytes.begin;
    const auto around = facts_.defs.parent[def];
    const auto o = cut == std::string_view::npos
                       ? lookup_.types_named(trait, around)
                       : lookup_.rust_path(trait.substr(0, cut), trait.substr(cut + 2),
                                           extract::RefContext::type, around);
    lookup_.at_ = kNone;
    for (const auto to : o.targets) {
        for (const auto row : members(to, self_.def_name[def])) {
            if (rec(to.file).surface().defs.kind[row] == kind) {
                edge(def, {to.file, row}, o.certain() && o.provenance == Provenance::resolved);
            }
        }
    }
}

void Overrides::object(std::uint32_t def) {
    const auto& defs = facts_.defs;
    lookup_.consulted_.insert(self_.def_name[def]);
    if (ws_.names.by_name(self_.def_name[def]).size() < 2) {
        return;
    }
    lookup_.at_ = defs.name_range[def].bytes.begin;
    const auto name = facts_.str(defs.name[def]);
    const TypeIn here{.type = {}, .file = file_, .enclosing = defs.parent[def], .at = lookup_.at_};
    auto at = lookup_.follow(facts_.receiver_of(def), here, false);
    at = at ? Wrappers(lookup_).holder(*at, name, false) : std::nullopt; // `Partial<Deps>`
    lookup_.at_ = kNone;
    if (!at) {
        return;
    }
    Lookup there(ws_, at->file, rec(at->file).surface(), lookup_.consulted_, lookup_.stems_);
    there.at_ = at->at;
    auto proven = Provenance::resolved;
    const auto type = there.type_in(*at, proven);
    if (!type || proven != Provenance::resolved) {
        return;
    }
    const auto found = lookup_.find_member(*type, name, extract::RefContext::read, 0);
    for (const auto to : found.value_or(std::vector<SymRef>{})) {
        if (!rec(to.file).is_static(to.def)) {
            edge(def, to, true);
        }
    }
}

void Overrides::edge(std::uint32_t own, SymRef overridden, bool sure) {
    out_.push_back({.from_def = own,
                    .to = overridden,
                    .kind = graph::EdgeKind::overrides,
                    .provenance = sure ? Provenance::resolved : Provenance::heuristic,
                    .candidates = 0});
}

} // namespace ulsp::analysis::resolve
