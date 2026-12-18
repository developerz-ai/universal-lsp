// Rust names: the items of an `impl` or a trait belong to the type and are
// reached through a path, a `use` is its block's own, and a module sees nothing
// of the one around it unless a `use` says so.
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
    const auto after =
        std::ranges::upper_bound(range, at_, {}, [](const auto& r) { return r.bytes.begin; });
    auto def =
        after == range.begin() ? kNone : static_cast<std::uint32_t>(after - range.begin() - 1);
    while (!holds(def)) {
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

std::optional<std::uint32_t> Lookup::rust_macro_block(std::uint32_t at) {
    ++ws_.candidates_examined;
    if (!rust_opaque_) {
        // Once a file: which blocks may have items written into them, and the modules
        // that start a scope of their own inside one.
        std::vector<std::pair<Sid, bool>> renamed; // asked already
        const auto is_renamed = [&](Sid name) {
            const auto seen = std::ranges::find(renamed, name, &std::pair<Sid, bool>::first);
            if (seen != renamed.end()) {
                return seen->second;
            }
            return renamed.emplace_back(name, rust_macro_renamed(name)).second;
        };
        std::vector<extract::Span> blocks;
        std::vector<bool> opaque;
        for (const auto& block : self_.macro_blocks) {
            blocks.push_back(block.span);
            opaque.push_back(block.opaque || std::ranges::any_of(block.standard, is_renamed));
        }
        std::vector<extract::Span> modules;
        for (std::uint32_t row = 0; row < facts_.defs.size(); ++row) {
            if (facts_.defs.kind[row] == DefKind::module) {
                modules.push_back(facts_.defs.range[row].bytes);
            }
        }
        rust_opaque_.emplace(blocks, opaque, modules);
    }
    return rust_opaque_->around(at);
}

bool Lookup::rust_macro_renamed(Sid name) {
    // `println!` is the standard one unless a macro of its name is declared in the
    // workspace, or a `use` of this file may bring another in: one that binds the
    // name, a glob through which the name leads anywhere or out of the workspace, or
    // a crate named alone (`#[macro_use] extern crate`).
    const auto text = ws_.strings.str(name);
    consult(text);
    if (std::ranges::any_of(ws_.names.by_name(name),
                            [](const auto& e) { return e.kind == DefKind::macro; })) {
        return true;
    }
    RustTrace trace;
    const auto renamed = std::ranges::any_of(ws_.rust.uses(file_).all, [&](const RustUse& use) {
        ++ws_.candidates_examined;
        if (!use.glob) {
            return use.path.size() == 1 || use.bound == text;
        }
        const auto through = ws_.rust.through(file_, use, text, RefContext::call, trace);
        return !through.refs.empty() || through.external;
    });
    rust_depend(trace);
    return renamed;
}

RustFound Lookup::rust_visible(std::string_view text, RustNeed need, std::uint32_t enclosing) {
    const auto name = consult(text);
    enclosing = rust_around(enclosing);
    const auto at = place(enclosing);
    const auto here = rust_space(enclosing);
    const auto& defs = facts_.defs;
    const auto wanted = [&](std::uint32_t row) {
        return accepts(need.value_or(RefContext::type), defs.kind[row]);
    };
    // The items of functions around the use, the innermost first: of the function,
    // then of the block in it. An item is seen in its own block alone.
    std::vector<std::pair<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t>> locals;
    auto macro = kNone; // `macro_rules!` is seen in the modules below it too
    for (const auto row : self_.by_name.find(name)) {
        const auto parent = defs.parent[row];
        const auto block = facts_.block_of(row);
        if (!wanted(row) || rust_associated(self_, row) || !visible_from(parent, enclosing) ||
            (!block.empty() && (at < block.begin || at >= block.end))) {
            continue;
        }
        if (parent != kNone && defs.kind[parent] != DefKind::module && rust_space(parent) == here) {
            locals.push_back({{parent, block.begin}, row});
        } else if (defs.kind[row] == DefKind::macro) {
            macro = row;
        }
    }
    std::ranges::sort(locals, std::greater{});
    const auto opaque = rust_macro_block(at);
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
        if (!kept.refs.empty() || kept.external) {
            found.add(kept);
            found.doubt = true;
        }
        found.doubt = found.doubt || doubt || (opaque && !std::ranges::all_of(found.refs, nested));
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
                                        : ws_.rust.path(here, use.path, need, use.bound, trace);
            missed = missed || one.refs.empty();
            conditional = conditional || use.conditional; // a crate not indexed too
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
    auto found = ws_.rust.item(here, text, need, here, trace);
    if (found.refs.empty() && !found.external && macro != kNone) {
        found.refs = {{file_, macro}};
    }
    if (!need && ws_.rust.undeclared(here, text)) {
        found.doubt = true;
    }
    if (!local.refs.empty()) {
        found.add(local);
        found.doubt = true; // every item around may be left out by its `#[cfg]`
    }
    return done(std::move(found));
}

Outcome Lookup::rust_outcome(RustFound found) const {
    auto o = Outcome::of(std::move(found.refs), graph::Provenance::resolved);
    if (o.kind == Outcome::Kind::none) {
        o.kind = found.external ? Outcome::Kind::external : Outcome::Kind::parked;
    } else if (found.doubt) {
        o.demote();
    }
    return o;
}

Outcome Lookup::rust_path(std::string_view path, std::string_view name, RefContext context,
                          std::uint32_t enclosing) {
    consult(name);
    std::vector<std::string> segments;
    for (auto rest = path;;) {
        const auto cut = rest.find("::");
        segments.emplace_back(rest.substr(0, cut));
        if (cut == std::string_view::npos) {
            break;
        }
        rest.remove_prefix(cut + 2);
    }
    const auto here = rust_space(rust_around(enclosing));
    const auto& first = segments.front();
    RustTrace trace;
    RustFound at;
    if (first == "crate" || first == "self" || first == "super" || first.empty()) {
        at = ws_.rust.path(here, segments, std::nullopt, {}, trace);
    } else {
        const auto start = rust_visible(first, std::nullopt, enclosing);
        at = ws_.rust.walk(start.refs, std::span(segments).subspan(1), std::nullopt, here, trace);
        at.doubt = at.doubt || start.doubt;
        at.external = at.external || start.external;
    }
    RustFound found{.refs = {}, .external = at.external, .doubt = at.doubt};
    for (const auto ref : at.refs) {
        const auto& facts = rec(ref.file).surface();
        if (ref.def != kNone && facts.defs.kind[ref.def] != DefKind::module) {
            found.add(
                {.refs = member_of(ref, name, context, 0), .external = false, .doubt = false});
            continue;
        }
        const RustSpace space{ref.file,
                              ref.def == kNone
                                  ? std::string{}
                                  : std::string(facts.str(facts.defs.qualified_name[ref.def]))};
        found.add(ws_.rust.item(space, name, context, here, trace));
    }
    rust_depend(trace);
    return rust_outcome(std::move(found));
}

bool Lookup::rust_impl_of(SymRef member, SymRef type) {
    const auto& facts = rec(type.file).surface();
    Lookup there(ws_, member.file, rec(member.file).surface(), consulted_, stems_);
    const auto found = there.rust_visible(facts.str(facts.defs.name[type.def]), std::nullopt,
                                          rec(member.file).surface().defs.parent[member.def]);
    return !found.doubt && found.refs == std::vector{type};
}

void Lookup::rust_imports(std::vector<ImportResolution>& imports) {
    if (self_.language != "rust") {
        return;
    }
    RustTrace trace;
    for (auto& import : imports) {
        import = {};
        import.external = true;
    }
    for (const auto& use : ws_.rust.uses(file_).all) {
        const auto found = ws_.rust.files(file_, use, trace);
        auto& import = imports[use.row];
        import.external = import.external && found.refs.empty();
        for (const auto ref : found.refs) {
            if (!found.doubt &&
                std::ranges::find(import.targets, ref.file) == import.targets.end()) {
                import.targets.push_back(ref.file);
            }
        }
    }
    rust_depend(trace);
}

} // namespace ulsp::analysis::resolve
