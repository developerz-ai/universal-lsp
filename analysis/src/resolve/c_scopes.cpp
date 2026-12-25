// C name lookup: the blocks around a use, then one file scope for everything
// else, which shows what the unit read before it. A struct, union or enum tag is
// in a name space of its own: `struct stat` and the function `stat` are two names.
#include "cpp_entities.hpp"
#include "cpp_lookup.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;

CNames c_names(const extract::FileFacts& facts, std::uint32_t def) {
    const auto& defs = facts.defs;
    const auto kind = defs.kind[def];
    if (!extract::names_type(kind) || kind == DefKind::type) {
        return {.tag = false, .ordinary = true};
    }
    const bool alias = (defs.modifiers[def] & extract::modifier::typedef_) != 0;
    // `typedef struct { ... } pair;` has no tag: its name comes after what it holds.
    const auto first = def + 1;
    const bool last = alias && first < defs.size() && defs.parent[first] == def &&
                      defs.range[first].bytes.begin < defs.name_range[def].bytes.begin;
    return {.tag = !last, .ordinary = alias};
}

std::optional<std::uint32_t> c_struct_in(const extract::FileFacts& facts, std::uint32_t def) {
    const auto& defs = facts.defs;
    const auto next = def + 1;
    const bool held = defs.kind[def] == DefKind::type && next < defs.size() &&
                      extract::names_type(defs.kind[next]) &&
                      defs.range[next].bytes.end <= defs.range[def].bytes.end;
    return held ? std::optional(next) : std::nullopt;
}

namespace {

/// A bare C name used as `context`, or a tag, can mean `def`.
bool names(const extract::FileFacts& facts, std::uint32_t def, RefContext context, bool tag) {
    const auto kind = facts.defs.kind[def];
    const auto named = c_names(facts, def);
    if (tag) {
        return named.tag;
    }
    const bool called_type = context == RefContext::call && extract::names_type(kind);
    return named.ordinary && !is_member(facts, def) && !called_type && cpp_accepts(context, kind);
}

} // namespace

Outcome CppLookup::c_name(std::string_view name, RefContext context, Site site, bool tag) {
    const auto sid = lookup_.consult(name);
    const auto at = from(site);
    const auto& record = rec(root_);
    const auto& facts = record.surface();
    bool sure = unit_->tu.complete();
    std::vector<SymRef> found;
    std::uint32_t opens = 0; // the innermost block that has one
    bool outer = true;       // it may be one further out that is meant
    for (const auto& local : local_definitions(sid, at, 0, extract::kNone)) {
        if (!names(facts, local.def, context, tag)) {
            continue;
        }
        if (!outer && local.opens < opens) {
            break; // hidden by those further in
        }
        opens = std::max(opens, local.opens);
        outer = outer && in_conditional(root_, facts.defs.range[local.def].bytes.begin, at);
        found.push_back({root_, local.def});
    }
    if (!tag && site.offset != extract::kNone) {
        const auto variable = variable_level(sid, at, opens);
        if (variable.hidden && !variable.conditional) {
            return Outcome::park(); // a parameter or a local variable, nearer than those
        }
        sure = sure && !variable.hidden;
    }
    if (outer) {
        const auto family = record.family;
        const auto add = [&](SymRef ref) {
            ++ws_.candidates_examined;
            const auto& there = rec(ref.file).surface();
            if (names(there, ref.def, context, tag) &&
                shown(ref.file, there.defs.name_range[ref.def].bytes.end, at)) {
                found.push_back(ref);
            }
        };
        for (const auto& e : ws_.names.by_qname(sid)) {
            if (e.family == family && e.global) {
                add(e.ref);
            }
        }
        for (const auto constant : ws_.names.global_constants(family, sid)) {
            add(constant); // an enumerator, whatever encloses its enum
        }
        const auto all = ws_.names.by_name(sid);
        if (found.empty() && all.size() <= std::size_t{4} * kCandidateCap) {
            for (const auto& e : all) { // a struct declared in another
                if (e.family == family && e.global) {
                    add(e.ref);
                }
            }
        }
    }
    prefer_own(found);
    merge_cpp_entities(ws_, root_, found);
    auto out = Outcome::of(std::move(found), graph::Provenance::resolved);
    if (!sure) {
        out.demote();
    }
    return out;
}

Outcome CppLookup::c_tag(std::string_view name, Site site) {
    auto o = c_name(name, RefContext::type, site, true);
    const auto all = ws_.names.by_name(lookup_.consult(name));
    if (o.kind != Outcome::Kind::none || all.size() > std::size_t{4} * kCandidateCap) {
        return o;
    }
    // Named before it is defined, as `struct node;` and `struct node *next(struct node *);`
    // are: what the unit defines further down, or what `struct node;` hides, another
    // file's or the system's.
    std::vector<SymRef> later;
    std::vector<SymRef> hidden;
    for (const auto& e : all) {
        ++ws_.candidates_examined;
        if (e.family != rec(root_).family || !e.global ||
            !c_names(rec(e.ref.file).surface(), e.ref.def).tag) {
            continue;
        }
        if (e.ref.file == root_ || unit_->tu.first(e.ref.file, 0)) {
            later.push_back(e.ref);
        } else if (!ws_.file_local(e)) {
            hidden.push_back(e.ref);
        }
    }
    if (!later.empty()) {
        o = Outcome::of(std::move(later), graph::Provenance::resolved);
        if (!unit_->tu.complete()) {
            o.demote();
        }
        return o;
    }
    o = Outcome::of(std::move(hidden), graph::Provenance::heuristic);
    o.demote();
    return o.kind == Outcome::Kind::none ? Outcome::park() : o;
}

} // namespace ulsp::analysis::resolve
