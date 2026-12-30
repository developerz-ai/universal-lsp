// What one C++ scope declares: definitions, using-declarations, enumerators,
// and the namespaces a path names.
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <iterator>
#include <utility>
#include <vector>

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

/// Names of one kind in an order that is theirs, as in_own_order.
std::vector<CppName> by_place(const Workspace& ws, std::vector<CppName> names) {
    std::ranges::sort(names, {},
                      [&](const CppName& e) { return std::pair{ws.files.path(e.file), e.row}; });
    return names;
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

bool CppLookup::Scopes::several() const {
    return std::ranges::count_if(found, [](const Scope& s) { return !s.opener; }) > 1;
}

CppScope CppLookup::scope_kind(const CppName& entry) const {
    const auto& facts = ws_.records[entry.file].surface();
    switch (entry.kind) {
    case CppName::Kind::alias:
        return facts.namespace_aliases->scope_kind[entry.row];
    case CppName::Kind::using_name:
    case CppName::Kind::using_enum:
        return facts.cpp->usings.scope_kind[entry.row];
    case CppName::Kind::hidden:
        return facts.cpp->hidden.scope_kind[entry.row];
    case CppName::Kind::macro:
    case CppName::Kind::specialization:
        break;
    }
    return CppScope::file;
}

/// Where `entry`'s own path is read from, when the statement precedes `at`.
std::optional<CppLookup::From> CppLookup::read_from(const CppName& entry, const From& at) const {
    const auto& facts = ws_.records[entry.file].surface();
    const auto statement = entry.kind == CppName::Kind::alias
                               ? facts.namespace_aliases->statement[entry.row]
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
        const bool free = !is_member(ws_.records[e.ref.file].surface(), e.ref.def) ||
                          extract::cpp_out_of_line(defs, e.ref.def);
        if (e.family == family && e.global && free && e.kind != DefKind::module &&
            cpp_accepts(context, e.kind) &&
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
    std::vector<std::pair<TuPoint, CppName>> usings;
    for (const auto& e : ws_.cpp_names.by_name(sid)) {
        if (!owner || e.owner != *owner || scope_kind(e) > CppScope::anonymous) {
            continue;
        }
        if (e.kind == CppName::Kind::using_name) {
            if (const auto from = read_from(e, at)) {
                usings.emplace_back(from->point, e);
            }
        } else if (e.kind == CppName::Kind::hidden) {
            const auto from = ws_.records[e.file].surface().cpp->hidden.at[e.row];
            if (shown(e.file, from, at) && !lookup_.cpp_alias_row(e)) {
                out.hidden = true;
                out.conditional = out.conditional && in_conditional(e.file, from, at);
            }
        }
    }
    // The last first: it reads all that one before it of the same namespace does.
    std::ranges::sort(usings, std::ranges::greater{});
    std::vector<Scope> bound;
    for (const auto& [point, e] : usings) {
        merge(out, introduced(e, name, context, at, &bound));
    }
    merge(out, enumerators(sid, context, at, [&](const CppName& e) {
              return owner && e.owner == *owner && scope_kind(e) <= CppScope::anonymous;
          }));
    return out;
}

std::optional<bool> CppLookup::names_enum(const CppName& entry, SymRef type, const From& at) {
    const auto from = read_from(entry, at);
    const auto& enums = rec(type.file).surface();
    const auto declared_at = enums.defs.name_range[type.def].bytes.end;
    const auto& facts = rec(entry.file).surface();
    const auto statement = facts.cpp->usings.statement[entry.row];
    if (!from || !unit_->tu.before(type.file, declared_at,
                                   unit_->tu.last_in(entry.file, statement.end, at.point))) {
        return std::nullopt;
    }
    const auto wanted = rec(type.file).def_qname[type.def];
    const auto path = facts.str(facts.cpp->usings.path[entry.row]);
    if (cpp_parent(path).empty() && !path.starts_with("::")) {
        // An unscoped enum is its own statement; next comes one the function
        // around declares.
        auto nearest = extract::kNone;
        for (const auto row : rec(entry.file).by_name.find(rec(type.file).def_name[type.def])) {
            const auto& defs = facts.defs;
            const auto around = defs.parent[row];
            if (defs.kind[row] != DefKind::enum_) {
                continue;
            }
            if (holds(defs.range[row].bytes, statement.begin)) {
                nearest = row;
                break;
            }
            if (around != extract::kNone && !extract::owns_members(defs.kind[around]) &&
                holds(defs.range[around].bytes, statement.begin) &&
                defs.range[row].bytes.end <= statement.begin) {
                nearest = row;
            }
        }
        if (nearest != extract::kNone) {
            return entry.file == type.file && nearest == type.def ? std::optional(true)
                                                                  : std::nullopt;
        }
    }
    const auto scopes = resolve_path(path, *from);
    const bool named = std::ranges::any_of(scopes.found, [&](const Scope& scope) {
        return !scope.type.empty() &&
               rec(scope.type.front().file).def_qname[scope.type.front().def] == wanted;
    });
    return named ? std::optional(!scopes.uncertain) : std::nullopt;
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
        if (e.kind != DefKind::enum_member || parent == extract::kNone ||
            record.language != "cpp") {
            continue;
        }
        CppFound found;
        bool conditional = true;
        std::vector<CppName> entries;
        std::ranges::copy_if(ws_.cpp_names.by_name(record.def_name[parent]),
                             std::back_inserter(entries), [&](const CppName& entry) {
                                 return entry.kind == CppName::Kind::using_enum && in(entry);
                             });
        for (const auto& entry : by_place(ws_, std::move(entries))) {
            if (const auto sure = names_enum(entry, {e.ref.file, parent}, at)) {
                const auto& usings = rec(entry.file).surface().cpp->usings;
                conditional = conditional &&
                              in_conditional(entry.file, usings.statement[entry.row].begin, at);
                found.uncertain = unit_->opaque || !*sure;
                add_target(found, e.ref, at);
                if (!conditional) {
                    break;
                }
            }
        }
        found.conditional = found.conditional || conditional;
        const auto again = std::ranges::unique(found.targets);
        found.targets.erase(again.begin(), again.end());
        merge(out, std::move(found));
    }
    return out;
}

CppFound CppLookup::introduced(const CppName& entry, std::string_view name, RefContext context,
                               const From& at, std::vector<Scope>* bound) {
    CppFound out;
    const auto from = read_from(entry, at);
    if (!from) {
        return out;
    }
    const auto& facts = rec(entry.file).surface();
    const auto path = facts.str(facts.cpp->usings.path[entry.row]);
    const auto look = [&](const Scope& scope, const From& here) {
        merge(out, in_scope(scope, name, context, here));
    };
    const bool global = path.starts_with("::") && path.rfind("::") == 0; // `using ::memcpy;`
    const auto around = global ? path.substr(0, 2) : cpp_parent(path);
    auto scopes = resolve_path(around, *from);
    const bool conditional = in_conditional(entry.file, from->offset, at);
    const auto fresh = [&](const Scope& scope) {
        return bound == nullptr || std::ranges::find(*bound, scope) == bound->end();
    };
    if (!scopes.found.empty() && std::ranges::none_of(scopes.found, fresh)) {
        return out;
    }
    for (const auto& scope : scopes.found) {
        look(scope, *from);
        if (bound != nullptr && !conditional && fresh(scope)) {
            bound->push_back(scope);
        }
    }
    // A header with no guard says it again: read earlier, the path may have
    // named another scope, whose functions stay bound too.
    for (const auto point : unit_->tu.reads(entry.file, from->offset, from->point)) {
        auto earlier = *from;
        earlier.point = point;
        for (auto& scope :
             point == from->point ? std::vector<Scope>{} : resolve_path(around, earlier).found) {
            if (std::ranges::find(scopes.found, scope) == scopes.found.end()) {
                look(scope, earlier);
                scopes.add(std::move(scope));
            }
        }
    }
    if (scopes.found.empty() || (global && !out.any())) {
        // Declared nowhere in the workspace: the name is bound all the same,
        // to something outside it.
        const auto sid = ws_.strings.find(cpp_untemplated(path.substr(global ? 2 : 0)));
        out.hidden = !sid || ws_.names.by_qname(*sid).empty();
        out.conditional = false;
    }
    out.conditional = out.conditional || conditional;
    out.uncertain =
        out.any() && (out.uncertain || scopes.uncertain || conditional || unit_->opaque);
    return out;
}

CppLookup::Scopes CppLookup::alias_target(const CppName& entry, const From& at) {
    const auto from = read_from(entry, at);
    if (!from) {
        return {};
    }
    const auto& facts = rec(entry.file).surface();
    const auto target = facts.str(facts.namespace_aliases->target[entry.row]);
    if (target.starts_with('#')) {
        // Which `#if` branch defines the macro is no question: whoever names the namespace
        // has it.
        Scopes opened;
        opened.add(Scope{.space = {}, .type = {}, .opener = lookup_.consult(target)});
        opened.uncertain = unit_->opaque;
        return opened;
    }
    auto out = resolve_path(target, *from);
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
                out.add(Scope{.space = path, .type = {}, .opener = {}});
                out.conditional = in_conditional(e.ref.file, defs.range[e.ref.def].bytes.begin, at);
                if (!out.conditional) {
                    break;
                }
            }
        }
    }
    if (const auto it = unit_->inlined.find(space); it != unit_->inlined.end()) {
        for (const auto& child : it->second) {
            out.add(scope_in(child, name, at, false));
        }
    }
    const auto owner = ws_.strings.find(space);
    std::vector<CppName> aliases;
    std::ranges::copy_if(ws_.cpp_names.by_name(ws_.strings.intern(name)),
                         std::back_inserter(aliases), [&](const CppName& e) {
                             return e.kind == CppName::Kind::alias && owner && e.owner == *owner &&
                                    !local_scope(scope_kind(e));
                         });
    std::vector<std::string_view> followed; // `namespace fs = lib;` again is the same `lib`
    for (const auto& e : by_place(ws_, std::move(aliases))) {
        const auto& facts = rec(e.file).surface();
        const auto target = facts.str(facts.namespace_aliases->target[e.row]);
        if (std::ranges::find(followed, target) != followed.end()) {
            continue;
        }
        auto found = alias_target(e, at);
        if (!found.found.empty() && !found.uncertain) {
            followed.push_back(target);
        }
        out.add(std::move(found));
    }
    if (out.found.empty()) {
        const auto cls = class_named(space, at);
        auto types = cls ? class_level(*cls, name, RefContext::type, at)
                         : declared(space, name, RefContext::type, at);
        out.uncertain = out.uncertain || types.uncertain;
        for (const auto type : outcome(std::move(types), RefContext::type).targets) {
            out.add(Scope{.space = {}, .type = {type}, .opener = {}});
        }
    }
    if (out.found.empty() && through_directives) {
        out.add(member_scope(shown_in(space, at), {space}, name, at));
    }
    return out;
}

CppLookup::Scopes CppLookup::member_scope(std::vector<Nominated> spaces, Spaces seen,
                                          std::string_view name, const From& at) {
    Scopes out;
    search_nominated(std::move(spaces), std::move(seen), at, [&](const Nominated& in) {
        auto found = scope_in(in.space, name, at, false);
        const bool none = found.found.empty();
        found.uncertain = found.uncertain || (in.unsure && !none);
        out.add(std::move(found));
        return none;
    });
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
        const auto& aliases = *rec(e.file).surface().namespace_aliases;
        const auto scope = aliases.scope[e.row];
        if (holds(scope, at.offset) && aliases.statement[e.row].end <= at.offset &&
            !excluded(e.file, aliases.statement[e.row].begin, at) &&
            (local == nullptr || scope.begin >= opens)) {
            local = &e;
            opens = scope.begin;
        }
    }
    if (local != nullptr) {
        return alias_target(*local, at);
    }
    Scopes out;
    if (at.file == root_ && at.offset != extract::kNone) { // `using K = Kind; K::Fire`, `struct K`
        const auto block = block_level(name, RefContext::type, at, 0, extract::kNone);
        for (const auto type : block.targets) {
            out.add(Scope{.space = {}, .type = {type}, .opener = {}});
        }
        if (!out.found.empty()) {
            out.uncertain = block.hidden || block.uncertain || block.conditional;
            return out;
        }
    }
    for (std::string_view space = at.owner;; space = cpp_parent(space)) {
        auto found = scope_in(std::string(space), name, at, true);
        // What an inner one found under an `#if` does not answer for this one.
        const bool answers = !found.conditional && (!found.found.empty() || found.uncertain);
        out.add(std::move(found));
        if (space.empty() || answers) {
            return out;
        }
    }
}

bool CppLookup::standard(const From& at) {
    const auto scopes = resolve_path("std", at);
    return !scopes.uncertain && std::ranges::all_of(scopes.found, [](const Scope& scope) {
        return scope.type.empty() && scope.space == "std";
    });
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
        next.uncertain =
            out.uncertain || macros_at(lookup_.consult(segment), RefContext::read, at).expands;
        if (out.found.empty()) {
            next.add(first_segment(segment, at));
        }
        for (const auto& scope : out.found) {
            if (scope.type.empty()) {
                auto in = member_scope({{.space = scope.space, .unsure = false}}, {}, segment, at);
                next.add(scope.opener ? behind(std::move(in), *scope.opener) : std::move(in));
                continue;
            }
            const auto found = in_type(scope.type.front(), segment, RefContext::type, at);
            next.uncertain = next.uncertain || (found.uncertain && !found.targets.empty());
            for (const auto type : found.targets) {
                next.add(Scope{.space = {}, .type = {type}, .opener = {}});
            }
        }
        if (next.found.empty()) {
            return next;
        }
        next.uncertain = next.uncertain || next.several();
        out = std::move(next);
    }
    return out;
}

} // namespace ulsp::analysis::resolve
