#include "cpp_lookup.hpp"

#include "closed_sets.hpp"
#include "cpp_entities.hpp"
#include "cpp_paths.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <limits>
#include <set>
#include <string_view>

namespace ulsp::analysis::resolve {

using extract::CppScope;
using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

namespace {

/// Units kept between lookups of one batch: a file's own, and those of the
/// files its receivers' types come from.
constexpr std::size_t kMaxUnits = 64;

std::shared_ptr<CppUnit> unit_of(Workspace& ws, FileId root) {
    if (const auto it = ws.cpp_units.find(root); it != ws.cpp_units.end()) {
        return it->second;
    }
    auto unit = std::make_shared<CppUnit>(ws, root);
    std::set<std::string_view> inlined;
    for (const auto file : unit->tu.files()) {
        const auto& facts = ws.records[file].surface();
        unit->opaque =
            unit->opaque || facts.cpp_preproc_sensitive || facts.unparsed || facts.partial;
        for (const auto row : facts.cpp->inline_namespaces) {
            const auto child = facts.str(facts.defs.qualified_name[row]);
            if (inlined.insert(child).second) {
                unit->inlined[std::string(cpp_parent(child))].emplace_back(child);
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
        out.owner = extract::owns_members(kind) ? name : cpp_parent(name);
    }
    return out;
}

bool CppLookup::visible(FileId file, std::uint32_t offset, std::uint32_t at) const {
    return shown(file, offset, from({.offset = at}));
}

std::optional<SymRef> CppLookup::class_named(const std::string& qualified, const From& at) const {
    ws_.candidates_examined.step();
    const auto sid = ws_.strings.find(qualified);
    if (!sid || qualified.empty()) {
        return std::nullopt;
    }
    std::optional<SymRef> best;
    int best_rank = 0;
    bool space = false;
    for (const auto& e : ws_.names.by_qname(*sid)) {
        ws_.candidates_examined.step();
        space = space || (e.kind == DefKind::module && in_unit(e.ref.file));
        if (e.family != rec(root_).family || !extract::names_type(e.kind) ||
            (e.ref.file != root_ && ws_.file_local(e) && !unit_->tu.first(e.ref.file, 0))) {
            continue;
        }
        // Its own unit's, then one with a body; a class no include shows
        // still owns the members defined out of line here.
        const auto& facts = rec(e.ref.file).surface();
        const bool seen = shown(e.ref.file, facts.defs.name_range[e.ref.def].bytes.end, at);
        const int rank = 1 + (seen ? 2 : 0) + (cpp_has_body(facts, e.ref.def) ? 1 : 0);
        // Between equals the one in the same namespace of a macro's, then the first path,
        // whichever file was read first.
        const auto nearer = [&](SymRef a, SymRef b) {
            const bool with_a = together(a, at);
            return with_a != together(b, at) ? with_a
                                             : ws_.files.path(a.file) < ws_.files.path(b.file);
        };
        if (!best || rank > best_rank || (rank == best_rank && nearer(e.ref, *best))) {
            best = e.ref;
            best_rank = rank;
        }
    }
    // `int test::open() {` with a `namespace test` here is of no class another program has.
    constexpr int seen_rank = 3;
    return space && best_rank < seen_rank ? std::nullopt : best;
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
        if (declared || !extract::callable(kind)) {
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
                                const From& at, CppFound* dependent) {
    CppFound out;
    const auto& record = rec(cls.file);
    const auto owner = record.def_qname[cls.def];
    const auto body = record.surface().defs.range[cls.def].bytes;
    const auto mine = [&](const CppName& e) {
        return e.file == cls.file && e.owner == owner && scope_kind(e) == CppScope::type;
    };
    const auto sid = ws_.strings.intern(name);
    for (const auto& e : ws_.cpp_names.by_name(sid, CppName::Kind::using_name, cls.file, owner)) {
        if (mine(e)) {
            merge(out, introduced(e, name, context, at));
        }
    }
    for (const auto& e : ws_.cpp_names.by_name(sid, CppName::Kind::hidden, cls.file, owner)) {
        ++ws_.candidates_examined;
        const auto declared_at = record.surface().cpp->hidden.at[e.row];
        if (mine(e) && body.begin <= declared_at && declared_at <= body.end &&
            !lookup_.cpp_alias_row(e) && !excluded(e.file, declared_at, at)) {
            out.hidden = true;
            out.conditional = out.conditional && in_conditional(e.file, declared_at, at);
        }
    }
    merge(out, enumerators(sid, context, at, mine));
    const auto& facts = record.surface();
    if (context != RefContext::call && cpp_accepts(context, facts.defs.kind[cls.def]) &&
        facts.str(facts.defs.name[cls.def]) == name) {
        add_target(out, cls, at); // inside a class its own name is the class
        // `int Store::size() {`, and no include shows a `Store`: a class of that name is one.
        out.uncertain = out.uncertain || !in_unit(cls.file);
        return out;
    }
    auto members = lookup_.member_of(cls, name, context, 0);
    if (dependent != nullptr) {
        auto independent = lookup_.cpp_independent(cls, name, context, members);
        if (independent.empty()) {
            dependent->targets.insert(dependent->targets.end(), members.begin(), members.end());
        }
        members = std::move(independent);
    }
    std::erase_if(members, [&](SymRef m) {
        return excluded(m.file, rec(m.file).surface().defs.range[m.def].bytes.begin, at);
    });
    // The first base that has it, of which another may have one too.
    out.uncertain =
        out.uncertain ||
        (!members.empty() && !lookup_.cpp_supplied(cls, name, context, dependent != nullptr));
    if (const auto here = defined_here(members)) {
        add_target(out, *here, at);
        return out;
    }
    for (const auto member : members) {
        add_target(out, member, at);
    }
    out.inherited = !out.any() && lookup_.base_may_have(cls, sid, dependent != nullptr);
    return out;
}

CppFound CppLookup::named_level(const std::string& owner, std::string_view name, RefContext context,
                                const From& at, CppFound* dependent) {
    if (const auto cls = class_named(owner, at)) {
        return class_level(*cls, name, context, at, dependent);
    }
    return namespace_level(owner, name, context, at);
}

CppFound CppLookup::in_namespaces(std::vector<Nominated> spaces, Spaces seen, std::string_view name,
                                  RefContext context, const From& at, bool qualified) {
    CppFound out;
    search_nominated(std::move(spaces), std::move(seen), at, [&](Nominated& in) {
        auto found = declared(in.space, name, context, at);
        in.unsure = in.unsure || found.uncertain;
        found.uncertain = in.unsure;
        const bool answers = found.any() && !found.conditional;
        merge(out, std::move(found));
        return !(qualified && answers);
    });
    return out;
}

CppFound CppLookup::in_namespace(const std::string& space, std::string_view name,
                                 RefContext context, const From& at) {
    return in_namespaces({{.space = space, .unsure = false}}, {}, name, context, at, true);
}

CppFound CppLookup::namespace_level(const std::string& space, std::string_view name,
                                    RefContext context, const From& at) {
    auto out = declared(space, name, context, at);
    prefer_own(out.targets);
    merge(out, in_namespaces(shown_in(space, at), {space}, name, context, at, false));
    if (!space.empty()) {
        add_definitions(out);
    }
    out.in_namespace = out.any();
    out.uncertain = out.uncertain || !unit_->tu.complete();
    return out;
}

CppFound CppLookup::unqualified(std::string_view name, RefContext context, Site site,
                                std::uint32_t call) {
    lookup_.consult(name);
    const auto& facts = rec(root_).surface();
    const auto& defs = facts.defs;
    auto enclosing = site.enclosing;
    if (context == RefContext::inherit && enclosing != extract::kNone &&
        extract::names_type(defs.kind[enclosing])) {
        enclosing = defs.parent[enclosing]; // a base is named from outside the class
    }
    const auto at = from({.offset = site.offset, .enclosing = enclosing});
    CppFound out;
    CppFound dependent;          // members of a base a template's parameter decides: not looked up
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
            if (extract::names_type(defs.kind[d])) {
                if (done(class_level({root_, d}, name, context, at, &dependent))) {
                    return;
                }
                continue;
            }
            if (done(fixture_level(d, name, context, at))) {
                return;
            }
            // `int lib::Store::size() { ... }`: the scopes its name spells.
            const auto parent = defs.parent[d];
            const auto around = parent == extract::kNone
                                    ? std::string{}
                                    : cpp_untemplated(facts.str(defs.qualified_name[parent]));
            for (auto owner = cpp_parent(full); owner.size() > around.size();
                 owner = cpp_parent(owner)) {
                if (done(named_level(std::string(owner), name, context, at, &dependent))) {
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
    if (!out.any() && !dependent.targets.empty()) {
        dependent.uncertain = true; // no other: some compilers do look there
        return dependent;
    }
    return out;
}

CppFound CppLookup::qualified(std::string_view path, std::string_view name, RefContext context,
                              Site site, std::string* canonical) {
    lookup_.consult(name);
    const auto at = from(site);
    const auto scopes = resolve_path(path, at);
    CppFound out;
    for (const auto& scope : scopes.found) {
        if (!scope.type.empty()) {
            merge(out, in_type(scope.type.front(), name, context, at));
            continue;
        }
        auto found = in_scope(scope, name, context, at);
        prefer_own(found.targets);
        add_definitions(found);
        merge(out, std::move(found));
        if (canonical != nullptr && !scope.opener && scopes.found.size() == 1) {
            *canonical = scope.space;
        }
    }
    out.uncertain = out.uncertain || scopes.uncertain || !unit_->tu.complete();
    return out;
}

bool CppLookup::member_using(SymRef cls, std::string_view name) {
    const auto owner = rec(cls.file).def_qname[cls.def];
    const auto usings =
        ws_.cpp_names.by_name(ws_.strings.intern(name), CppName::Kind::using_name, cls.file, owner);
    return std::ranges::any_of(usings,
                               [&](const CppName& e) { return scope_kind(e) == CppScope::type; });
}

Outcome CppLookup::outcome(CppFound found, RefContext context) const {
    lookup_.keep_viable(found.targets);
    merge_cpp_entities(ws_, root_, found.targets);
    if (found.targets.empty()) {
        Outcome out;
        out.kind = found.hidden ? Outcome::Kind::parked : Outcome::Kind::none;
        return out;
    }
    const auto at = from({.offset = lookup_.at_});
    const auto doubtful = [&](SymRef t) {
        return in_conditional(t.file, rec(t.file).surface().defs.range[t.def].bytes.begin, at);
    };
    if (context != RefContext::type && context != RefContext::inherit) {
        // `struct box { } box;`: the variable hides the class of its scope, which is `struct box`.
        // Its type is what says that it is one: `class API Box;` is read as a variable `Box`, and
        // `Box(T) -> Box<T>;` as a function, and both mean the class.
        FlatSet<Sid> values;
        for (const auto t : found.targets) {
            const auto& defs = rec(t.file).surface().defs;
            const auto type = rec(t.file).surface().str(defs.type[t.def]);
            if (extract::holds_value(defs.kind[t.def]) && !doubtful(t) &&
                type.substr(0, type.find('*')) == rec(t.file).surface().str(defs.name[t.def])) {
                values.insert(rec(t.file).def_qname[t.def]);
            }
        }
        std::erase_if(found.targets, [&](SymRef t) {
            return extract::names_type(rec(t.file).surface().defs.kind[t.def]) &&
                   values.contains(rec(t.file).def_qname[t.def]);
        });
    }
    // Forward declarations of a class whose body is in view add nothing.
    const auto bodied = [&](SymRef t) {
        const auto& facts = rec(t.file).surface();
        return extract::names_type(facts.defs.kind[t.def]) && cpp_has_body(facts, t.def);
    };
    const auto same = [&](SymRef t) {
        return extract::names_type(rec(t.file).surface().defs.kind[t.def]) &&
               rec(t.file).def_qname[t.def] ==
                   rec(found.targets.front().file).def_qname[found.targets.front().def];
    };
    if (context != RefContext::read && std::ranges::all_of(found.targets, same) &&
        std::ranges::any_of(found.targets, bodied)) {
        std::erase_if(found.targets, [&](SymRef t) { return !bodied(t); });
    }
    // `class X;`, and two are written out, for two programs or two platforms: the one this file
    // reads, else it is one of them.
    for (std::size_t i = 0, declared = found.targets.size(); i < declared; ++i) {
        const auto written = cpp_written_out(ws_, found.targets[i]);
        const auto read = [&](SymRef t) { return in_unit(t.file); };
        if (std::ranges::count_if(written, read) == 1) {
            found.targets[i] = *std::ranges::find_if(written, read);
            continue;
        }
        found.targets.insert(found.targets.end(), written.begin(), written.end());
        found.uncertain = found.uncertain || !written.empty();
    }
    // The one its arguments leave may be the one an `#if` holds.
    const bool certain = !found.uncertain && !found.hidden && !found.conditional &&
                         std::ranges::none_of(found.targets, doubtful);
    auto out = Outcome::of(std::move(found.targets), Provenance::resolved);
    // The first scope that has the name hides all further out: of a class, whatever its bases
    // have. A namespace is open, so all of the unit has to have been read.
    const auto member = [&](SymRef t) { return is_member(rec(t.file).surface(), t.def); };
    out.closed = out.kind == Outcome::Kind::candidates &&
                 ClosedSets::one_name(lookup_, out.targets) &&
                 (unit_->tu.complete() || std::ranges::all_of(out.targets, member));
    if (!certain) {
        out.demote();
    }
    return out;
}

} // namespace ulsp::analysis::resolve
