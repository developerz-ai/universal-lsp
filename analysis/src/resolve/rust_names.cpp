// Rust names: the items of an `impl` or a trait belong to the type and are
// reached through a path, a `use` is its block's own, and a module sees nothing
// of the one around it unless a `use` says so.
#include "closed_sets.hpp"
#include "lookup.hpp"
#include "records.hpp"

#include <algorithm>
#include <optional>
#include <tuple>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::kNone;
using extract::RefContext;

bool rust_associated(const FileRecord& r, std::uint32_t def) {
    if (r.language != "rust") {
        return false;
    }
    const auto& facts = r.surface();
    const auto parent = facts.defs.parent[def];
    if (parent == kNone) { // an `impl` is no definition: its type is the qualifier
        return facts.str(facts.defs.qualified_name[def]) != facts.str(facts.defs.name[def]);
    }
    const auto name = facts.str(facts.defs.qualified_name[def]);
    return facts.defs.kind[parent] == DefKind::interface ||
           name.substr(0, name.rfind(r.sep)) != facts.str(facts.defs.qualified_name[parent]);
}

bool rust_out_of_line(const FileRecord& r, std::uint32_t def) {
    const auto& defs = r.surface().defs;
    return r.language == "rust" && defs.kind[def] == DefKind::module &&
           defs.signature[def].end == defs.range[def].bytes.end; // no body after the head
}

std::uint32_t Lookup::rust_around(std::uint32_t enclosing) const {
    const auto& range = facts_.defs.range;
    const auto holds = [&](std::uint32_t def) {
        return def == kNone || (range[def].bytes.begin <= at_ && at_ < range[def].bytes.end);
    };
    if (at_ == kNone || holds(enclosing)) {
        return enclosing;
    }
    // `impl Area for shapes::Shape`: the type has the base, and names it out here.
    return rust_def_at(at_);
}

std::uint32_t Lookup::rust_def_at(std::uint32_t at) const {
    const auto& range = facts_.defs.range;
    const auto after =
        std::ranges::upper_bound(range, at, {}, [](const auto& r) { return r.bytes.begin; });
    auto def =
        after == range.begin() ? kNone : static_cast<std::uint32_t>(after - range.begin() - 1);
    while (def != kNone && (at < range[def].bytes.begin || at >= range[def].bytes.end)) {
        def = facts_.defs.parent[def];
    }
    return def;
}

RustSpace Lookup::rust_space(std::uint32_t def) const {
    while (def != kNone && facts_.defs.kind[def] != DefKind::module) {
        def = facts_.defs.parent[def];
    }
    return {file_, def == kNone ? std::string{}
                                : std::string(facts_.str(facts_.defs.qualified_name[def]))};
}

void Lookup::rust_depend(RustTrace trace) {
    const bool asks_roots = ws_.rust.asks_roots(file_);
    for (const std::string_view root : {"lib", "main"}) { // where the crate starts
        trace.stems.insert(ws_.strings.intern(root));
        if (asks_roots) { // and whether a `mod lib;` above makes one no root
            trace.names.insert(ws_.strings.intern(root));
        }
    }
    consulted_.insert(trace.names.begin(), trace.names.end());
    for (const auto stem : trace.stems) {
        if (rust_stems_.insert(stem).second) {
            stems_.emplace_back(ws_.strings.str(stem));
        }
    }
}

/// `found`, where a build leaves out all of `nearer`, which hides it: either is meant.
static void beside(RustFound& found, const RustFound& nearer) {
    if (nearer.refs.empty() && !nearer.external) {
        return;
    }
    const bool either = (found.external || !found.refs.empty()) && found.refs != nearer.refs;
    found.add(nearer);
    found.absent = true;
    found.doubt = found.doubt || either || (nearer.external && !nearer.refs.empty());
}

RustFound Lookup::rust_visible(std::string_view text, RustNeed need, std::uint32_t enclosing) {
    const auto name = consult(text);
    enclosing = rust_around(enclosing);
    const auto at = place(enclosing);
    const auto here = rust_space(enclosing);
    const auto& defs = facts_.defs;
    // A `macro_rules!` is reached by its place in the text (rust_macro), not as an item.
    const auto wanted = [&](std::uint32_t row) {
        return defs.kind[row] != DefKind::macro &&
               (need ? rust_accepts(*need, defs.kind[row])
                     : accepts(RefContext::type, defs.kind[row]));
    };
    // The items of functions around the use, the innermost first: of the function,
    // then of the block in it. An item is seen in its own block alone.
    std::vector<std::pair<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t>> locals;
    for (const auto row : self_.by_name.find(name)) {
        const auto parent = defs.parent[row];
        const auto block = facts_.block_of(row);
        if (!wanted(row) || rust_associated(self_, row) || !visible_from(parent, enclosing) ||
            (!block.empty() && (at < block.begin || at >= block.end))) {
            continue;
        }
        if (parent != kNone && defs.kind[parent] != DefKind::module && rust_space(parent) == here) {
            locals.push_back({{parent, block.begin}, row});
        }
    }
    std::ranges::sort(locals, std::greater{});
    // Not for a macro: rustc refuses one a macro writes over another in scope.
    const auto opaque = need == RefContext::macro ? std::nullopt : rust_macro_block(at);
    // The innermost level hides those around it, unless an `#[cfg]` may leave all of
    // it out: then the next one out is an answer too, down to the module's.
    std::vector<std::uint32_t> items; // several when `#[cfg]` picks one
    std::vector<std::size_t> ends;    // of each level in `items`, the innermost first
    bool settled = false;             // the last level holds for certain
    for (std::size_t i = 0; i < locals.size() && !settled;) {
        settled = true;
        for (const auto level = locals[i].first; i < locals.size() && locals[i].first == level;
             ++i) {
            items.push_back(locals[i].second);
            settled = settled && !self_.rust_conditional(locals[i].second);
        }
        ends.push_back(items.size());
    }

    // The blocks around it, from the innermost out.
    struct Step {
        std::uint32_t begin;
        std::uint32_t end;
        bool glob;
        const RustUse* use;
    };

    const auto& uses = ws_.rust.uses(file_);
    std::vector<Step> steps;
    const auto gather = [&](const auto& entry) {
        if (const auto& use = uses.all[entry.row]; use.in_block && use.space == here.inner) {
            steps.push_back({entry.begin, entry.end, use.glob, &use});
        }
        return true;
    };
    uses.named.around(name, at, gather);
    uses.globs.around(0, at, gather);
    std::ranges::stable_sort(steps, [](const Step& a, const Step& b) {
        return std::tie(b.begin, a.glob) < std::tie(a.begin, b.glob);
    });
    // `use crate::a; use a::f;`: used() starts at the module, and the block has another `a`.
    const auto starts_in_a_block = [&](const RustUse& use) {
        bool any = false;
        if (const auto first = ws_.strings.find(use.path.front())) {
            uses.named.around(
                *first, facts_.imports.range[use.row].bytes.begin, [&](const auto& entry) {
                    const auto& other = uses.all[entry.row];
                    any = other.in_block && other.space == here.inner && other.row != use.row;
                    return !any;
                });
        }
        return any;
    };
    RustTrace trace;
    bool doubt = false;
    // What a `use` an `#[cfg]` may leave out answered: the next answer out is one too.
    RustFound kept;
    // In a block a macro may write any item into, only an item written in a block
    // inside it is certain: whatever else answers, it may write one that hides it.
    const auto nested = [&](SymRef ref) {
        const auto block =
            ref.file == file_ && ref.def != kNone ? facts_.block_of(ref.def) : extract::Span{};
        return !block.empty() && block.begin > *opaque;
    };
    const auto done = [&](RustFound found) {
        rust_depend(trace);
        beside(found, kept);
        // Where the build leaves it out, std's own of that name is meant.
        found.doubt = found.doubt || doubt || (found.absent && rust_prelude_name(text)) ||
                      (opaque && !std::ranges::all_of(found.refs, nested));
        return found;
    };
    for (std::size_t i = 0; i < steps.size();) {
        const auto level = steps[i];
        // The levels of items written in the block, or in one inside it that may have
        // ended. One that holds for certain hides the `use`s of the block; items an
        // `#[cfg]` may all leave out hide nothing, and are answers beside them.
        std::size_t in = 0;
        while (in < ends.size() &&
               defs.range[items[in == 0 ? 0 : ends[in - 1]]].bytes.begin >= level.begin &&
               defs.range[items[in == 0 ? 0 : ends[in - 1]]].bytes.end <= level.end) {
            ++in;
        }
        if (in != 0 && in == ends.size() && settled) {
            doubt = doubt || !level.glob;
            break;
        }
        RustFound found;
        bool missed = false;
        bool conditional = false;
        for (; i < steps.size() && steps[i].begin == level.begin && steps[i].glob == level.glob;
             ++i) {
            const auto& use = *steps[i].use;
            const auto one = level.glob ? ws_.rust.through(file_, use, text, need, trace)
                                        : ws_.rust.used(here, use, need, trace);
            missed = missed || one.refs.empty();
            found.doubt = found.doubt || (!use.path.empty() && starts_in_a_block(use));
            // A crate not indexed too, and what a glob finds under an `#[cfg]` of its own.
            conditional = conditional || use.conditional || (level.glob && one.absent);
            found.add(one);
        }
        if (level.glob && found.refs.empty()) {
            doubt = doubt || found.external; // it may have the name
            continue;
        }
        if (found.refs.empty() && !found.external) {
            continue;
        }
        found.doubt = found.doubt || (missed && !level.glob); // `#[cfg]`
        if (in != 0) {
            RustFound written{.refs = {}, .external = false, .doubt = true};
            for (std::size_t k = 0; k < ends[in - 1]; ++k) {
                written.refs.push_back({file_, items[k]});
            }
            found.add(written);
        }
        if (!conditional) {
            return done(std::move(found));
        }
        kept.add(found); // the build may leave this `use` out: on to the next one
    }
    RustFound local;
    for (const auto item : items) {
        local.refs.push_back({file_, item});
    }
    if (settled) {
        return done(std::move(local));
    }
    const bool nearer = !local.refs.empty() || !kept.refs.empty();
    auto found = nearer ? ws_.rust.one_of(here, text, need, here, trace)
                        : ws_.rust.item(here, text, need, here, trace);
    if (!need && ws_.rust.undeclared(here, text)) {
        found.doubt = true;
    }
    beside(found, local); // every item around may be left out by its `#[cfg]`
    return done(std::move(found));
}

RustFound Lookup::rust_macro(std::string_view text, std::uint32_t enclosing) {
    consult(text);
    RustTrace trace;
    auto found = ws_.rust.textual(file_, text, at_, trace);
    if (found.refs.empty()) {
        found = rust_visible(text, RefContext::macro, enclosing);
    }
    if (found.refs.empty() && !found.external) {
        found = ws_.rust.macros_of_crates(file_, text, trace);
    }
    rust_depend(trace);
    return found;
}

Outcome Lookup::rust_outcome(RustFound found) {
    auto o = Outcome::of(std::move(found.refs), graph::Provenance::resolved);
    if (o.kind == Outcome::Kind::none) {
        o.kind = found.external ? Outcome::Kind::external : Outcome::Kind::parked;
        return o;
    }
    o.closed = o.kind == Outcome::Kind::candidates &&
               ClosedSets::one_name(*this, o.targets); // `impl Store<u8>`, `impl Store<u16>`
    if (!found.sure() || !rust_handed_on(o)) {
        o.demote();
    }
    return o;
}

Outcome Lookup::rust_path(std::string_view path, std::string_view name, RefContext context,
                          std::uint32_t enclosing) {
    consult(name);
    std::vector<std::string> segments;
    for (auto rest = path == "::" ? std::string_view{} : path;;) {
        const auto cut = rest.find("::");
        segments.emplace_back(rest.substr(0, cut));
        if (cut == std::string_view::npos) {
            break;
        }
        rest.remove_prefix(cut + 2);
    }
    const auto here = rust_space(rust_around(enclosing));
    auto& first = segments.front();
    if (first == "$crate") { // in a `macro_rules!`: the crate that is written in
        first = "crate";
    }
    RustTrace trace;
    RustFound at;
    if (first == "crate" || first == "self" || first == "super" || first.empty()) {
        at = ws_.rust.path(here, segments, std::nullopt, {}, trace);
    } else {
        auto start = rust_visible(first, std::nullopt, enclosing);
        // Nothing in view has the name, or a file no `mod` declares: a crate of it.
        if ((start.refs.empty() && !start.external) || ws_.rust.undeclared(here, first)) {
            if (auto crate = ws_.rust.crate_named(here, first, trace);
                !crate.refs.empty() || crate.external) {
                start = std::move(crate);
            }
        }
        start = ws_.rust.or_crate(std::move(start), here, first, trace);
        at = ws_.rust.walk(start, std::span(segments).subspan(1), std::nullopt, here, trace);
        at.external = at.external || start.external;
    }
    RustFound found;
    found.external = at.external;
    found.doubt = at.doubt;
    const bool of_value = std::exchange(rust_value_, false); // `Shape::Square` is no value
    std::vector<SymRef> modules;
    for (const auto start : at.refs) {
        const auto ref = rust_unaliased(start);
        const auto& facts = rec(ref.file).surface();
        if (ref.def != kNone && facts.defs.kind[ref.def] != DefKind::module) {
            RustFound members;
            members.refs = member_of(ref, name, context, 0);
            // Of two types an `#[cfg]` picks one of, what the other has instead is not told.
            members.doubt = members.refs.empty() && at.refs.size() > 1;
            found.add(members);
            continue;
        }
        modules.push_back(ref);
    }
    found.add(ws_.rust.in_each(modules, at.refs.size() > 1, name, context, here, trace));
    found.follow(at);
    rust_value_ = of_value;
    rust_depend(trace);
    return rust_outcome(std::move(found));
}

SymRef Lookup::rust_unaliased(SymRef type) {
    // `type A = B; type B = C;`, and cycles in broken source (`type A = A::B;`).
    for (auto walks = walks_; walks < kMaxWalks && type.def != kNone; ++walks) {
        const auto& facts = rec(type.file).surface();
        const auto target = extract::wrapped(facts.str(facts.defs.type[type.def])).type;
        const auto parent = facts.defs.parent[type.def];
        // `type Output = Item;` in an `impl`: another one of the trait may say another.
        if (facts.defs.kind[type.def] != DefKind::type || target.empty() ||
            (parent != kNone && facts.defs.kind[parent] != DefKind::module)) {
            break;
        }
        Lookup there(ws_, type.file, facts, consulted_, stems_);
        there.walks_ = static_cast<std::uint8_t>(walks + 1);
        auto provenance = graph::Provenance::resolved;
        const auto next = there.type_named(target, parent, provenance);
        if (!next || provenance != graph::Provenance::resolved) {
            break;
        }
        type = *next;
    }
    return type;
}

Outcome Lookup::rust_members_of_any(const Outcome& types, std::string_view name,
                                    RefContext context) {
    std::vector<SymRef> maybe;
    for (const auto type : types.targets) {
        const auto found = member_of(type, name, context, 0);
        maybe.insert(maybe.end(), found.begin(), found.end());
    }
    auto o = Outcome::of(std::move(maybe), graph::Provenance::heuristic);
    o.demote();
    return o;
}

bool Lookup::rust_impl_of(SymRef member, SymRef type) {
    const auto& facts = rec(type.file).surface();
    Lookup there(ws_, member.file, rec(member.file).surface(), consulted_, stems_);
    const auto found = there.rust_visible(facts.str(facts.defs.name[type.def]), std::nullopt,
                                          rec(member.file).surface().defs.parent[member.def]);
    return found.sure() && found.refs == std::vector{type};
}

void Lookup::prefer_inherent(std::vector<SymRef>& found) const {
    std::optional<SymRef> own;
    for (const auto each : found) {
        const auto& facts = rec(each.file).surface();
        if (facts.defs.kind[each.def] != DefKind::method) {
            return;
        }
        if (!facts.receiver_of(each.def).empty()) {
            continue; // a trait's
        }
        if (own || rec(each.file).rust_conditional(each.def)) {
            return; // an `impl` for some of its values, or for some builds
        }
        own = each;
    }
    if (!own || found.size() == 1) {
        return;
    }
    const auto takes = [&](SymRef each) {
        return rec(each.file).surface().parameters_of(each.def);
    };
    // `x.load()` looks for what takes `x`, then for what takes `&x`: only of two that take the
    // same is a type's own first. A path (`Store::load`) names its own whatever that takes.
    const auto how = takes(*own);
    if (how.empty() || (rust_value_ && !std::ranges::all_of(found, [&](SymRef each) {
                            return takes(each) == how;
                        }))) {
        return;
    }
    // One the caller may not name is passed over.
    const auto seen = rec(own->file).surface().defs.visibility[own->def];
    if (seen == extract::Visibility::public_ ||
        ws_.rust.sees_private({ws_.asking, {}}, *own, seen == extract::Visibility::internal)) {
        found.assign(1, *own);
    }
}

std::optional<SymRef> Lookup::rust_impl_type(std::uint32_t def, std::string_view name) {
    const auto& defs = facts_.defs;
    const auto parent = defs.parent[def];
    auto type = name;
    if (parent != kNone) { // `mod a { impl Circle { .. } }`: `Circle`, as `a` names it
        type.remove_prefix(facts_.str(defs.qualified_name[parent]).size() + self_.sep.size());
    }
    const auto here = std::exchange(at_, defs.range[def].bytes.begin);
    auto provenance = graph::Provenance::resolved;
    auto found = type_named(type, parent, provenance);
    at_ = here;
    if (!found) { // under an `#[cfg]`, say: the one its own file has
        for (const auto row : self_.rust_qualified.find(consult(name))) {
            if (accepts(RefContext::type, defs.kind[row])) {
                if (found) {
                    return std::nullopt;
                }
                found = SymRef{file_, row};
            }
        }
    }
    return found;
}

bool Lookup::rust_reaches(const NameEntry& e, RefContext context) {
    if (e.kind != (context == RefContext::call ? DefKind::method : DefKind::field)) {
        return false;
    }
    const auto& defs = rec(e.ref.file).surface().defs;
    if (e.kind != DefKind::field || defs.visibility[e.ref.def] == extract::Visibility::public_) {
        return true; // a trait's method is as visible as the trait, and spells nothing
    }
    // A variant's field is as visible as the enum: only a struct's may be private.
    const auto owner = defs.parent[e.ref.def];
    if (owner == kNone || defs.kind[owner] == DefKind::enum_member) {
        return true;
    }
    return ws_.rust.sees_private(rust_space(rust_around(kNone)), e.ref,
                                 defs.visibility[e.ref.def] == extract::Visibility::internal);
}

void Lookup::rust_imports(std::vector<ImportResolution>& imports) {
    if (self_.language != "rust") {
        return;
    }
    RustTrace trace;
    std::vector<bool> inside(imports.size()); // some of what the statement names is here
    for (auto& import : imports) {
        import = {};
    }
    for (const auto& use : ws_.rust.uses(file_).all) {
        const auto found = ws_.rust.files(file_, use, trace);
        auto& import = imports[use.row];
        inside[use.row] = inside[use.row] || !found.refs.empty();
        for (const auto ref : found.refs) {
            if (found.sure() &&
                std::ranges::find(import.targets, ref.file) == import.targets.end()) {
                import.targets.push_back(ref.file);
            }
        }
    }
    for (std::size_t row = 0; row < imports.size(); ++row) {
        imports[row].external = !inside[row]; // not before every `use` is read
    }
    rust_depend(trace);
}

} // namespace ulsp::analysis::resolve
