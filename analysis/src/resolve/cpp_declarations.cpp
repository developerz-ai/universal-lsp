// What one C++ scope declares: definitions, using-declarations, enumerators,
// and the namespaces a path or a using-directive names.
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "lookup.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::CppScope;
using extract::DefKind;
using extract::RefContext;
using extract::Span;

namespace {

/// Alias and using chains longer than this are a cycle in broken code.
constexpr int kMaxHops = 16;

bool holds(Span span, std::uint32_t at) {
    return span.begin <= at && at < span.end;
}

bool local_scope(CppScope kind) {
    return kind == CppScope::block || kind == CppScope::anonymous;
}

} // namespace

void CppLookup::Scopes::add(Scope scope) {
    if (std::ranges::find(found, scope) == found.end()) {
        found.push_back(std::move(scope));
    }
}

void CppLookup::Scopes::add(Scopes other) {
    uncertain = uncertain || other.uncertain;
    for (auto& scope : other.found) {
        add(std::move(scope));
    }
}

CppScope CppLookup::scope_kind(const CppName& entry) const {
    const auto& facts = ws_.records[entry.file].surface();
    switch (entry.kind) {
    case CppName::Kind::alias:
        return facts.namespace_aliases.scope_kind[entry.row];
    case CppName::Kind::using_name:
    case CppName::Kind::using_enum:
        return facts.cpp->usings.scope_kind[entry.row];
    case CppName::Kind::hidden:
        return facts.cpp->hidden.scope_kind[entry.row];
    case CppName::Kind::macro:
        break;
    }
    return CppScope::file;
}

/// Where `entry`'s own path is read from, when the statement precedes `at`.
std::optional<CppLookup::From> CppLookup::read_from(const CppName& entry, const From& at) const {
    const auto& facts = ws_.records[entry.file].surface();
    const auto statement = entry.kind == CppName::Kind::alias
                               ? facts.namespace_aliases.statement[entry.row]
                               : facts.cpp->usings.statement[entry.row];
    if (at.depth >= kMaxHops || !unit_->tu.last(entry.file, statement.end, at.point) ||
        excluded(entry.file, statement.begin, at)) {
        return std::nullopt;
    }
    return From{.file = entry.file,
                .offset = statement.begin,
                .point = unit_->tu.last_in(entry.file, statement.begin, at.point),
                .owner = std::string(ws_.strings.str(entry.owner)),
                .depth = at.depth + 1};
}

void CppLookup::add_target(CppFound& found, SymRef target, const From& at) const {
    const auto begin = ws_.records[target.file].surface().defs.range[target.def].bytes.begin;
    found.conditional = found.conditional && in_conditional(target.file, begin, at);
    found.targets.push_back(target);
}

CppFound CppLookup::declared(const std::string& space, std::string_view name, RefContext context,
                             const From& at) {
    CppFound out;
    const auto family = ws_.records[root_].family;
    const auto qualified = ws_.strings.find(cpp_join(space, name));
    for (const auto& e :
         qualified ? ws_.names.by_qname(*qualified) : std::span<const NameEntry>{}) {
        ++ws_.candidates_examined;
        const auto& defs = ws_.records[e.ref.file].surface().defs;
        // `void ns::f() {}` is tagged a method: here its owner is a namespace.
        const bool free = !member_kind(e.kind) || extract::cpp_out_of_line(defs, e.ref.def);
        if (e.family == family && e.global && free && e.kind != DefKind::module &&
            accepts(context, e.kind) &&
            shown(e.ref.file, defs.name_range[e.ref.def].bytes.end, at)) {
            add_target(out, e.ref, at);
        }
    }
    if (const auto it = unit_->inlined.find(space); it != unit_->inlined.end()) {
        for (const auto& child : it->second) {
            merge(out, declared(child, name, context, at));
        }
    }
    const auto sid = ws_.strings.intern(name);
    const auto owner = ws_.strings.find(space);
    for (const auto& e : ws_.cpp_names.by_name(sid)) {
        if (!owner || e.owner != *owner || scope_kind(e) > CppScope::anonymous) {
            continue;
        }
        if (e.kind == CppName::Kind::using_name) {
            merge(out, introduced(e, name, context, at));
        } else if (e.kind == CppName::Kind::hidden) {
            const auto from = ws_.records[e.file].surface().cpp->hidden.at[e.row];
            if (shown(e.file, from, at)) {
                out.hidden = true;
                out.conditional = out.conditional && in_conditional(e.file, from, at);
            }
        }
    }
    merge(out, enumerators(sid, context, at, [&](const CppName& e) {
              return owner && e.owner == *owner && scope_kind(e) <= CppScope::anonymous;
          }));
    return out;
}

bool CppLookup::names_enum(const CppName& entry, SymRef type, const From& at) {
    const auto from = read_from(entry, at);
    const auto& enums = ws_.records[type.file].surface();
    const auto declared_at = enums.defs.name_range[type.def].bytes.end;
    const auto& facts = ws_.records[entry.file].surface();
    const auto statement = facts.cpp->usings.statement[entry.row];
    if (!from || !unit_->tu.before(type.file, declared_at,
                                   unit_->tu.last_in(entry.file, statement.end, at.point))) {
        return false;
    }
    const auto wanted = enums.str(enums.defs.qualified_name[type.def]);
    const auto path = facts.str(facts.cpp->usings.path[entry.row]);
    if (const auto qualifier = cpp_parent(path); !qualifier.empty()) {
        const auto scopes = resolve_path(qualifier, *from);
        return std::ranges::any_of(scopes.found, [&](const Scope& scope) {
            const auto owner =
                scope.type.empty()
                    ? scope.space
                    : std::string(ws_.strings.str(
                          rec(scope.type.front().file).def_qname[scope.type.front().def]));
            return cpp_join(owner, enums.str(enums.defs.name[type.def])) == wanted;
        });
    }
    return cpp_encloses(cpp_parent(wanted), from->owner) ||
           (entry.file == type.file && holds(enums.defs.range[type.def].bytes, statement.begin));
}

CppFound CppLookup::enumerators(Sid name, RefContext context, const From& at,
                                const std::function<bool(const CppName&)>& in) {
    CppFound out;
    if (context != RefContext::read) {
        return out;
    }
    for (const auto& e : ws_.names.by_name(name)) {
        const auto& record = rec(e.ref.file);
        const auto parent = record.surface().defs.parent[e.ref.def];
        if (e.kind != DefKind::constant || parent == extract::kNone || record.language != "cpp") {
            continue;
        }
        for (const auto& entry : ws_.cpp_names.by_name(record.def_name[parent])) {
            if (entry.kind == CppName::Kind::using_enum && in(entry) &&
                names_enum(entry, {e.ref.file, parent}, at)) {
                add_target(out, e.ref, at);
                out.uncertain = out.uncertain || unit_->opaque;
                break;
            }
        }
    }
    return out;
}

/// What the block scopes of the root file opening in [begin, end) bind `name`
/// to at `at`: the innermost one that binds it at all.
CppFound CppLookup::block_level(std::string_view name, RefContext context, const From& at,
                                std::uint32_t begin, std::uint32_t end) {
    const auto& facts = ws_.records[root_].surface();
    const auto inside = [&](Span scope) {
        return holds(scope, at.offset) && scope.begin >= begin && scope.begin < end;
    };
    const auto sid = ws_.strings.intern(name);
    std::vector<std::pair<std::uint32_t, CppName>> bindings;
    for (const auto& e : ws_.cpp_names.by_name(sid)) {
        if (e.file != root_ || scope_kind(e) != CppScope::block) {
            continue;
        }
        if (e.kind == CppName::Kind::hidden && !excluded(root_, facts.cpp->hidden.at[e.row], at) &&
            facts.cpp->hidden.at[e.row] <= at.offset && inside(facts.cpp->hidden.scope[e.row])) {
            bindings.emplace_back(facts.cpp->hidden.scope[e.row].begin, e);
        } else if (e.kind == CppName::Kind::using_name &&
                   facts.cpp->usings.statement[e.row].end <= at.offset &&
                   inside(facts.cpp->usings.scope[e.row])) {
            bindings.emplace_back(facts.cpp->usings.scope[e.row].begin, e);
        }
    }
    std::ranges::stable_sort(bindings, std::ranges::greater{},
                             &std::pair<std::uint32_t, CppName>::first);
    CppFound out;
    auto scope = begin;
    for (const auto& [opens, entry] : bindings) {
        if (out.any() && !out.conditional && opens < scope) {
            break;
        }
        scope = opens;
        CppFound found;
        if (entry.kind == CppName::Kind::hidden) {
            found.hidden = true;
            found.conditional = in_conditional(root_, facts.cpp->hidden.at[entry.row], at);
        } else {
            found = introduced(entry, name, context, at);
        }
        merge(out, std::move(found));
    }
    // `using enum` binds the enumerators it has, not every name: it counts
    // only where it is further in than what bound the name above.
    auto best = out.any() ? scope + 1 : begin;
    CppFound by_enum;
    const auto& usings = facts.cpp->usings;
    for (std::uint32_t row = 0; row < usings.size(); ++row) {
        if (usings.enumerators[row] == 0 || usings.scope_kind[row] != CppScope::block ||
            usings.statement[row].end > at.offset || !inside(usings.scope[row]) ||
            usings.scope[row].begin < best) {
            continue;
        }
        auto found = enumerators(sid, context, at,
                                 [&](const CppName& e) { return e.file == root_ && e.row == row; });
        if (found.any()) {
            if (usings.scope[row].begin > best) {
                by_enum = {};
            }
            best = usings.scope[row].begin;
            merge(by_enum, std::move(found));
        }
    }
    return by_enum.any() ? by_enum : out;
}

CppFound CppLookup::introduced(const CppName& entry, std::string_view name, RefContext context,
                               const From& at) {
    CppFound out;
    const auto from = read_from(entry, at);
    if (!from) {
        return out;
    }
    const auto& facts = rec(entry.file).surface();
    const auto path = facts.str(facts.cpp->usings.path[entry.row]);
    const auto scopes = resolve_path(cpp_parent(path), *from);
    for (const auto& scope : scopes.found) {
        std::vector<std::string> seen;
        merge(out, scope.type.empty() ? in_namespace(scope.space, name, context, *from, true, seen)
                                      : class_level(scope.type.front(), name, context, *from));
    }
    if (scopes.found.empty()) {
        // Declared nowhere in the workspace: the name is bound all the same,
        // to something outside it.
        const auto sid = ws_.strings.find(cpp_untemplated(path));
        out.hidden = !sid || ws_.names.by_qname(*sid).empty();
        out.conditional = false;
    }
    const bool conditional = in_conditional(entry.file, from->offset, at);
    out.conditional = out.conditional || conditional;
    out.uncertain =
        out.any() && (out.uncertain || scopes.uncertain || conditional || unit_->opaque);
    return out;
}

bool CppLookup::applies(const CppDirective& directive, const From& at) const {
    if (directive.point > at.point || excluded(directive.file, directive.statement, at)) {
        return false;
    }
    if (local_scope(directive.kind)) {
        return directive.file == at.file && holds(directive.scope, at.offset);
    }
    return cpp_encloses(directive.owner, at.owner);
}

const std::vector<CppDirective>& CppLookup::directives() {
    auto& out = unit_->directives;
    if (unit_->directives_read) {
        return out; // while being built: the ones before, which is all that counts
    }

    struct Row {
        TuPoint point;
        FileId file;
        std::uint32_t row;
    };

    std::vector<Row> rows;
    for (const auto file : unit_->tu.files()) {
        const auto& table = rec(file).surface().namespace_directives;
        for (std::uint32_t i = 0; i < table.size(); ++i) {
            // In a class body it is ill-formed; in another file's block or
            // anonymous namespace it ends with that file.
            if (table.scope_kind[i] != CppScope::type &&
                (file == root_ || !local_scope(table.scope_kind[i]))) {
                rows.push_back({unit_->tu.first_in(file, table.statement[i].end), file, i});
            }
        }
    }
    std::ranges::sort(rows, {}, &Row::point);
    unit_->directives_read = true;
    From anywhere; // the list serves every reference, inside the same `#if` or not
    anywhere.file = extract::kNone;
    for (const auto& row : rows) {
        const auto& record = rec(row.file);
        const auto& facts = record.surface();
        const auto& table = facts.namespace_directives;
        const From from{.file = row.file,
                        .offset = table.statement[row.row].begin,
                        .point = unit_->tu.first_in(row.file, table.statement[row.row].begin),
                        .owner =
                            std::string(ws_.strings.str(record.cpp_owners->directives[row.row])),
                        .depth = 0};
        auto scopes = resolve_path(facts.str(table.name[row.row]), from);
        const bool uncertain = scopes.uncertain || unit_->opaque || facts.syntax_errors ||
                               in_conditional(row.file, from.offset, anywhere);
        for (auto& scope : scopes.found) {
            if (scope.type.empty()) {
                out.push_back({.file = row.file,
                               .scope = table.scope[row.row],
                               .kind = table.scope_kind[row.row],
                               .point = row.point,
                               .statement = from.offset,
                               .owner = from.owner,
                               .target = std::move(scope.space),
                               .uncertain = uncertain});
            }
        }
    }
    return out;
}

CppLookup::Scopes CppLookup::alias_target(const CppName& entry, const From& at) {
    const auto from = read_from(entry, at);
    if (!from) {
        return {};
    }
    const auto& facts = rec(entry.file).surface();
    auto out = resolve_path(facts.str(facts.namespace_aliases.target[entry.row]), *from);
    out.uncertain = out.uncertain || unit_->opaque || in_conditional(entry.file, from->offset, at);
    return out;
}

CppLookup::Scopes CppLookup::scope_in(const std::string& space, std::string_view name,
                                      const From& at, bool through_directives) {
    Scopes out;
    const auto path = cpp_join(space, name);
    if (const auto sid = ws_.strings.find(path)) {
        for (const auto& e : ws_.names.by_qname(*sid)) {
            const auto& defs = rec(e.ref.file).surface().defs;
            if (e.kind == DefKind::module && rec(e.ref.file).language == "cpp" &&
                shown(e.ref.file, defs.name_range[e.ref.def].bytes.end, at)) {
                out.add(Scope{.space = path, .type = {}});
                break;
            }
        }
    }
    if (const auto it = unit_->inlined.find(space); it != unit_->inlined.end()) {
        for (const auto& child : it->second) {
            out.add(scope_in(child, name, at, false));
        }
    }
    const auto owner = ws_.strings.find(space);
    for (const auto& e : ws_.cpp_names.by_name(ws_.strings.intern(name))) {
        if (e.kind == CppName::Kind::alias && owner && e.owner == *owner &&
            !local_scope(scope_kind(e))) {
            out.add(alias_target(e, at));
        }
    }
    if (out.found.empty()) {
        const auto cls = class_named(space, at);
        auto types = cls ? class_level(*cls, name, RefContext::type, at)
                         : declared(space, name, RefContext::type, at);
        out.uncertain = out.uncertain || types.uncertain;
        for (const auto type : outcome(std::move(types), RefContext::type).targets) {
            out.add(Scope{.space = {}, .type = {type}});
        }
    }
    if (out.found.empty() && through_directives) {
        const auto& all = directives();
        for (std::size_t i = 0; i < all.size(); ++i) { // the vector may grow under us
            if (const auto directive = all[i];
                applies(directive, at) && cpp_common(directive.owner, directive.target) == space) {
                auto found = scope_in(directive.target, name, at, false);
                found.uncertain = found.uncertain || (directive.uncertain && !found.found.empty());
                out.add(std::move(found));
            }
        }
    }
    return out;
}

CppLookup::Scopes CppLookup::first_segment(std::string_view name, const From& at) {
    const auto sid = ws_.strings.find(name);
    if (!sid || (ws_.names.by_name(*sid).empty() && ws_.cpp_names.by_name(*sid).empty())) {
        return {}; // `std`: no scope in any file can have it
    }
    const CppName* local = nullptr;
    std::uint32_t opens = 0;
    for (const auto& e : ws_.cpp_names.by_name(*sid)) {
        if (e.kind != CppName::Kind::alias || e.file != at.file || !local_scope(scope_kind(e))) {
            continue;
        }
        const auto& aliases = rec(e.file).surface().namespace_aliases;
        const auto scope = aliases.scope[e.row];
        if (holds(scope, at.offset) && aliases.statement[e.row].end <= at.offset &&
            (local == nullptr || scope.begin >= opens)) {
            local = &e;
            opens = scope.begin;
        }
    }
    if (local != nullptr) {
        return alias_target(*local, at);
    }
    for (std::string_view space = at.owner;; space = cpp_parent(space)) {
        if (auto found = scope_in(std::string(space), name, at, true);
            !found.found.empty() || found.uncertain || space.empty()) {
            return found;
        }
    }
}

CppLookup::Scopes CppLookup::resolve_path(std::string_view path, const From& at) {
    const std::string plain = cpp_untemplated(path);
    std::string_view rest = plain;
    Scopes out;
    if (rest.starts_with("::")) {
        rest.remove_prefix(2);
        out.add(Scope{});
    }
    while (!rest.empty()) {
        const auto cut = rest.find("::");
        const auto segment = rest.substr(0, cut);
        rest = cut == std::string_view::npos ? std::string_view{} : rest.substr(cut + 2);
        Scopes next;
        next.uncertain = out.uncertain || macro_before(lookup_.consult(segment), at.point);
        if (out.found.empty()) {
            next.add(first_segment(segment, at));
        }
        for (const auto& scope : out.found) {
            if (scope.type.empty()) {
                next.add(scope_in(scope.space, segment, at, false));
                continue;
            }
            for (const auto type :
                 class_level(scope.type.front(), segment, RefContext::type, at).targets) {
                next.add(Scope{.space = {}, .type = {type}});
            }
        }
        if (next.found.empty()) {
            return next;
        }
        next.uncertain = next.uncertain || next.found.size() > 1;
        out = std::move(next);
    }
    return out;
}

} // namespace ulsp::analysis::resolve
