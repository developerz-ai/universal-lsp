#include "cpp_lookup.hpp"

#include "cpp_paths.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <limits>

namespace ulsp::analysis::resolve {

using extract::CppScope;
using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

namespace {

/// Units kept between lookups of one batch: a file's own, and those of the
/// files its receivers' types come from.
constexpr std::size_t kMaxUnits = 64;

bool class_kind(DefKind kind) {
    return kind == DefKind::class_ || kind == DefKind::interface || kind == DefKind::type;
}

/// `class X { ... }`, not the forward declaration `class X;`.
bool has_body(const extract::FileFacts& facts, std::uint32_t def) {
    return facts.defs.range[def].bytes.end > facts.defs.name_range[def].bytes.end;
}

std::shared_ptr<CppUnit> unit_of(Workspace& ws, FileId root) {
    if (const auto it = ws.cpp_units.find(root); it != ws.cpp_units.end()) {
        return it->second;
    }
    auto unit = std::make_shared<CppUnit>(ws, root);
    for (const auto file : unit->tu.files()) {
        const auto& facts = ws.records[file].surface();
        unit->opaque =
            unit->opaque || facts.cpp_preproc_sensitive || facts.unparsed || facts.partial;
        for (const auto row : facts.cpp->inline_namespaces) {
            const std::string child(facts.str(facts.defs.qualified_name[row]));
            auto& children = unit->inlined[std::string(cpp_parent(child))];
            if (std::ranges::find(children, child) == children.end()) {
                children.push_back(child);
            }
        }
    }
    if (ws.cpp_units.size() >= kMaxUnits) {
        ws.cpp_units.clear();
    }
    ws.cpp_units.emplace(root, unit);
    return unit;
}

} // namespace

CppLookup::CppLookup(Lookup& lookup)
    : lookup_(lookup), ws_(lookup.ws_), root_(lookup.file_), unit_(unit_of(ws_, root_)) {}

const FileRecord& CppLookup::rec(FileId file) const {
    return ws_.records[file];
}

void CppLookup::merge(CppFound& into, CppFound from) {
    if (!from.any()) {
        return;
    }
    into.targets.insert(into.targets.end(), from.targets.begin(), from.targets.end());
    into.hidden = into.hidden || from.hidden;
    into.uncertain = into.uncertain || from.uncertain;
    into.conditional = into.conditional && from.conditional;
    into.in_namespace = into.in_namespace || from.in_namespace;
}

CppLookup::From CppLookup::from(Site site) const {
    constexpr auto end = std::numeric_limits<std::uint32_t>::max();
    From out{.file = root_, .offset = site.offset, .point = {end, end}, .owner = {}, .depth = 0};
    if (site.offset != extract::kNone) {
        out.point = unit_->tu.first_in(root_, site.offset);
    }
    if (site.enclosing != extract::kNone) {
        const auto& facts = rec(root_).surface();
        const auto name = cpp_untemplated(facts.str(facts.defs.qualified_name[site.enclosing]));
        const auto kind = facts.defs.kind[site.enclosing];
        out.owner = kind == DefKind::module || class_kind(kind) ? name : cpp_parent(name);
    }
    return out;
}

bool CppLookup::visible(FileId file, std::uint32_t offset, std::uint32_t at) const {
    return shown(file, offset, from({.offset = at}));
}

std::optional<SymRef> CppLookup::class_named(const std::string& qualified, const From& at) const {
    const auto sid = ws_.strings.find(qualified);
    if (!sid || qualified.empty()) {
        return std::nullopt;
    }
    std::optional<SymRef> best;
    int best_rank = 0;
    for (const auto& e : ws_.names.by_qname(*sid)) {
        if (e.family != rec(root_).family || !class_kind(e.kind) ||
            (e.file_local && e.ref.file != root_ && !unit_->tu.first(e.ref.file, 0))) {
            continue;
        }
        // Its own unit's, then one with a body; a class no include shows
        // still owns the members defined out of line here.
        const auto& facts = rec(e.ref.file).surface();
        const bool seen = shown(e.ref.file, facts.defs.name_range[e.ref.def].bytes.end, at);
        const int rank = 1 + (seen ? 2 : 0) + (has_body(facts, e.ref.def) ? 1 : 0);
        // Between equals the first path, whichever file was read first.
        if (!best || rank > best_rank ||
            (rank == best_rank && ws_.files.path(e.ref.file) < ws_.files.path(best->file))) {
            best = e.ref;
            best_rank = rank;
        }
    }
    return best;
}

std::optional<SymRef> CppLookup::defined_here(std::span<const SymRef> members) const {
    const auto out_of_line = [&](SymRef m) {
        return extract::cpp_out_of_line(rec(m.file).surface().defs, m.def);
    };
    std::optional<SymRef> declared;
    for (const auto member : members) {
        if (out_of_line(member)) {
            continue;
        }
        const auto kind = rec(member.file).surface().defs.kind[member.def];
        if (declared || (kind != DefKind::function && kind != DefKind::method)) {
            return std::nullopt; // an overload set, or no function
        }
        declared = member;
    }
    if (!declared) {
        return std::nullopt;
    }
    std::optional<SymRef> only;
    for (const auto& e : ws_.names.by_qname(rec(declared->file).def_qname[declared->def])) {
        if (e.ref.file == root_ && out_of_line(e.ref) && lookup_.takes_arguments(e.ref)) {
            if (only) {
                return std::nullopt;
            }
            only = e.ref;
        }
    }
    return only;
}

CppFound CppLookup::class_level(SymRef cls, std::string_view name, RefContext context,
                                const From& at) {
    CppFound out;
    const auto& record = rec(cls.file);
    const auto owner = record.def_qname[cls.def];
    const auto body = record.surface().defs.range[cls.def].bytes;
    const auto mine = [&](const CppName& e) {
        return e.file == cls.file && e.owner == owner && scope_kind(e) == CppScope::type;
    };
    const auto sid = ws_.strings.intern(name);
    for (const auto& e : ws_.cpp_names.by_name(sid)) {
        if (!mine(e)) {
            continue;
        }
        if (e.kind == CppName::Kind::using_name) {
            merge(out, introduced(e, name, context, at));
        } else if (e.kind == CppName::Kind::hidden) {
            const auto declared_at = record.surface().cpp->hidden.at[e.row];
            if (body.begin <= declared_at && declared_at <= body.end) {
                out.hidden = true;
                out.conditional = out.conditional && in_conditional(e.file, declared_at, at);
            }
        }
    }
    merge(out, enumerators(sid, context, at, mine));
    const auto& facts = record.surface();
    if (context != RefContext::call && accepts(context, facts.defs.kind[cls.def]) &&
        facts.str(facts.defs.name[cls.def]) == name) {
        add_target(out, cls, at); // inside a class its own name is the class
        return out;
    }
    const auto members = lookup_.member_of(cls, name, context, 0);
    if (const auto here = defined_here(members)) {
        add_target(out, *here, at);
        return out;
    }
    for (const auto member : members) {
        add_target(out, member, at);
    }
    out.inherited = !out.any() && lookup_.base_may_have(cls, sid);
    return out;
}

CppFound CppLookup::named_level(const std::string& owner, std::string_view name, RefContext context,
                                const From& at) {
    if (const auto cls = class_named(owner, at)) {
        return class_level(*cls, name, context, at);
    }
    return namespace_level(owner, name, context, at);
}

CppFound CppLookup::in_namespace(const std::string& space, std::string_view name,
                                 RefContext context, const From& at, bool qualified,
                                 std::vector<std::string>& seen) {
    CppFound out;
    if (std::ranges::find(seen, space) != seen.end()) {
        return out;
    }
    seen.push_back(space);
    out = declared(space, name, context, at);
    if (qualified && out.any() && !out.conditional) {
        return out; // a qualified name follows directives only when the namespace has no such name
    }
    const auto& all = directives();
    for (std::size_t i = 0; i < all.size(); ++i) { // the vector may grow under us
        const auto directive = all[i];
        if (directive.owner != space || directive.kind > CppScope::anonymous ||
            directive.point > at.point || excluded(directive.file, directive.statement, at)) {
            continue;
        }
        auto found = in_namespace(directive.target, name, context, at, qualified, seen);
        found.uncertain = found.uncertain || unsure(directive, at);
        merge(out, std::move(found));
    }
    return out;
}

CppFound CppLookup::namespace_level(const std::string& space, std::string_view name,
                                    RefContext context, const From& at) {
    auto out = declared(space, name, context, at);
    prefer_own(out.targets);
    const auto& all = directives();
    std::vector<std::string> seen{space};
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto directive = all[i];
        if (!applies(directive, at) || cpp_common(directive.owner, directive.target) != space) {
            continue;
        }
        auto found = in_namespace(directive.target, name, context, at, false, seen);
        found.uncertain = found.uncertain || unsure(directive, at);
        merge(out, std::move(found));
    }
    if (!space.empty()) {
        add_definitions(out);
    }
    out.in_namespace = out.any();
    out.uncertain = out.uncertain || !unit_->tu.complete();
    return out;
}

void CppLookup::add_definitions(CppFound& found) const {
    const auto shown = found.targets;
    for (const auto target : shown) {
        const auto& record = rec(target.file);
        const auto function = [](DefKind kind) {
            return kind == DefKind::function || kind == DefKind::method;
        };
        if (target.file == root_ || !record.header ||
            !function(record.surface().defs.kind[target.def])) {
            continue;
        }
        for (const auto& e : ws_.names.by_qname(record.def_qname[target.def])) {
            if (e.family == record.family && e.global && !e.file_local && function(e.kind) &&
                !rec(e.ref.file).header && !unit_->tu.first(e.ref.file, 0) &&
                same_function(target, e.ref).value_or(true)) {
                found.targets.push_back(e.ref);
            }
        }
    }
}

CppFound CppLookup::unqualified(std::string_view name, RefContext context, Site site,
                                std::uint32_t call) {
    const auto sid = lookup_.consult(name);
    const auto& record = rec(root_);
    const auto& facts = record.surface();
    const auto& defs = facts.defs;
    auto enclosing = site.enclosing;
    if (context == RefContext::inherit && enclosing != extract::kNone &&
        class_kind(defs.kind[enclosing])) {
        enclosing = defs.parent[enclosing]; // a base is named from outside the class
    }
    const auto at = from({.offset = site.offset, .enclosing = enclosing});
    CppFound out;
    auto inner = extract::kNone; // block scopes opening before this are still to search
    const auto done = [&](CppFound level) {
        const bool stop = level.any() && !level.conditional;
        out.uncertain = out.uncertain || level.inherited;
        merge(out, std::move(level));
        return stop;
    };
    const auto search = [&] {
        for (auto d = enclosing; d != extract::kNone; d = defs.parent[d]) {
            const auto begin = defs.range[d].bytes.begin;
            if (site.offset != extract::kNone &&
                done(block_level(name, context, at, begin, inner))) {
                return;
            }
            inner = begin;
            const auto full = cpp_untemplated(facts.str(defs.qualified_name[d]));
            if (defs.kind[d] == DefKind::module) {
                if (done(namespace_level(full, name, context, at))) {
                    return;
                }
                continue;
            }
            if (class_kind(defs.kind[d])) {
                if (done(class_level({root_, d}, name, context, at))) {
                    return;
                }
                continue;
            }
            CppFound locals; // a local class, a function declared in the body
            for (const auto row : record.by_name.find(sid)) {
                if (defs.parent[row] == d && accepts(context, defs.kind[row]) &&
                    defs.name_range[row].bytes.end <= site.offset &&
                    !excluded(root_, defs.range[row].bytes.begin, at)) {
                    add_target(locals, {root_, row}, at);
                }
            }
            if (done(std::move(locals))) {
                return;
            }
            // `int lib::Store::size() { ... }`: the scopes its name spells.
            const auto parent = defs.parent[d];
            const auto around = parent == extract::kNone
                                    ? std::string{}
                                    : cpp_untemplated(facts.str(defs.qualified_name[parent]));
            for (auto owner = cpp_parent(full); owner.size() > around.size();
                 owner = cpp_parent(owner)) {
                if (done(named_level(std::string(owner), name, context, at))) {
                    return;
                }
            }
        }
        if (site.offset == extract::kNone || !done(block_level(name, context, at, 0, inner))) {
            done(namespace_level({}, name, context, at));
        }
    };
    search();
    if (call != extract::kNone) {
        associated(out, call, name, at);
    }
    out.uncertain = out.uncertain || macro_before(sid, at.point);
    return out;
}

void CppLookup::associated(CppFound& found, std::uint32_t call, std::string_view name,
                           const From& at) {
    const auto function = [&](SymRef t) {
        const auto kind = rec(t.file).surface().defs.kind[t.def];
        return kind == DefKind::function || kind == DefKind::method;
    };
    if (found.hidden ||
        (found.any() && !(found.in_namespace && std::ranges::all_of(found.targets, function)))) {
        return; // a member, a local or a non-function: no argument-dependent lookup
    }
    const auto& cpp = *lookup_.facts_.cpp;
    const auto rows = std::ranges::equal_range(cpp.argument_call, call);
    std::vector<std::string> spaces;
    bool unknown = false;
    for (auto row = rows.begin(); row != rows.end(); ++row) {
        const auto type = lookup_.facts_.str(
            cpp.argument_type[static_cast<std::size_t>(row - cpp.argument_call.begin())]);
        if (type.starts_with("std::")) {
            continue;
        }
        bool known = false;
        for (const auto& scope : type == "?" ? Scopes{}.found : resolve_path(type, at).found) {
            if (!scope.type.empty()) {
                known = true;
                associated_spaces(scope.type.front(), spaces, unknown, 0);
            }
        }
        unknown = unknown || !known;
    }
    CppFound added;
    for (const auto& space : spaces) {
        merge(added, declared(space, name, RefContext::call, at));
    }
    // What ordinary lookup found stays as certain as it was, and another
    // file's declaration of this file's definition is no second function.
    std::erase_if(added.targets, [&](SymRef t) {
        return !function(t) || std::ranges::any_of(found.targets, [&](SymRef f) {
            return f == t ||
                   (f.file == root_ && t.file != root_ && same_function(f, t).value_or(false));
        });
    });
    added.hidden = false;
    if (!added.targets.empty()) {
        added.uncertain = added.uncertain || unknown || !unit_->tu.complete();
        add_definitions(added);
        merge(found, std::move(added));
    }
}

/// The namespaces `type` associates: its own and its bases'.
void CppLookup::associated_spaces(SymRef type, std::vector<std::string>& spaces, bool& unknown,
                                  int depth) {
    constexpr int max_bases = 4;
    const auto& record = rec(type.file);
    const auto& facts = record.surface();
    auto owner = facts.defs.parent[type.def];
    while (owner != extract::kNone && facts.defs.kind[owner] != DefKind::module) {
        owner = facts.defs.parent[owner];
    }
    std::string space(owner == extract::kNone ? std::string_view{}
                                              : facts.str(facts.defs.qualified_name[owner]));
    // An inline namespace is looked up with the one around it.
    for (auto around = unit_->inlined.find(std::string(cpp_parent(space)));
         !space.empty() && around != unit_->inlined.end() &&
         std::ranges::find(around->second, space) != around->second.end();
         around = unit_->inlined.find(std::string(cpp_parent(space)))) {
        space = around->first;
    }
    if (std::ranges::find(spaces, space) == spaces.end()) {
        spaces.push_back(std::move(space));
    }
    Lookup there(ws_, type.file, facts, lookup_.consulted_, lookup_.stems_);
    for (const auto r : record.bases.find(type.def)) {
        const auto base = depth < max_bases ? there.proven_base(r) : std::nullopt;
        if (base && *base != type) {
            associated_spaces(*base, spaces, unknown, depth + 1);
        } else {
            unknown = true;
        }
    }
}

CppFound CppLookup::qualified(std::string_view path, std::string_view name, RefContext context,
                              Site site, std::string* canonical) {
    const auto sid = lookup_.consult(name);
    const auto at = from(site);
    const auto scopes = resolve_path(path, at);
    CppFound out;
    for (const auto& scope : scopes.found) {
        if (!scope.type.empty()) {
            merge(out, class_level(scope.type.front(), name, context, at));
            continue;
        }
        std::vector<std::string> seen;
        auto found = in_namespace(scope.space, name, context, at, true, seen);
        prefer_own(found.targets);
        add_definitions(found);
        merge(out, std::move(found));
        if (canonical != nullptr && scopes.found.size() == 1) {
            *canonical = scope.space;
        }
    }
    out.uncertain =
        out.uncertain || scopes.uncertain || macro_before(sid, at.point) || !unit_->tu.complete();
    return out;
}

bool CppLookup::member_using(SymRef cls, std::string_view name) {
    const auto owner = rec(cls.file).def_qname[cls.def];
    return std::ranges::any_of(
        ws_.cpp_names.by_name(ws_.strings.intern(name)), [&](const CppName& e) {
            return e.kind == CppName::Kind::using_name && e.file == cls.file && e.owner == owner &&
                   scope_kind(e) == CppScope::type;
        });
}

Outcome CppLookup::outcome(CppFound found, RefContext context) const {
    lookup_.keep_viable(found.targets);
    if (found.targets.empty()) {
        Outcome out;
        out.kind = found.hidden ? Outcome::Kind::parked : Outcome::Kind::none;
        return out;
    }
    // Forward declarations of a class whose body is in view add nothing.
    const auto bodied = [&](SymRef t) {
        const auto& facts = rec(t.file).surface();
        return class_kind(facts.defs.kind[t.def]) && has_body(facts, t.def);
    };
    const auto same = [&](SymRef t) {
        return class_kind(rec(t.file).surface().defs.kind[t.def]) &&
               rec(t.file).def_qname[t.def] ==
                   rec(found.targets.front().file).def_qname[found.targets.front().def];
    };
    if (context != RefContext::read && std::ranges::all_of(found.targets, same) &&
        std::ranges::any_of(found.targets, bodied)) {
        std::erase_if(found.targets, [&](SymRef t) { return !bodied(t); });
    }
    // The one its arguments leave may be the one an `#if` holds.
    const auto at = from({.offset = lookup_.at_});
    const auto doubtful = [&](SymRef t) {
        return in_conditional(t.file, rec(t.file).surface().defs.range[t.def].bytes.begin, at);
    };
    const bool certain = !found.uncertain && !found.hidden && !found.conditional &&
                         std::ranges::none_of(found.targets, doubtful);
    auto out = Outcome::of(std::move(found.targets), Provenance::resolved);
    if (!certain) {
        out.demote();
    }
    return out;
}

} // namespace ulsp::analysis::resolve
