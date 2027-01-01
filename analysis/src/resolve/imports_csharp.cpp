// C# `using`: an alias names one declaration, a plain directive a namespace
// whose types are then visible by their short names.
#include "imports.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <ranges>
#include <utility>

namespace ulsp::analysis::resolve::detail {
namespace {

using extract::DefKind;
using extract::RefContext;

std::string_view parent_namespace(std::string_view name) {
    const auto cut = name.rfind('.');
    return cut == std::string_view::npos ? std::string_view{} : name.substr(0, cut);
}

std::string qualify(std::string_view space, std::string_view name) {
    return space.empty() ? std::string(name) : std::string(space) + "." + std::string(name);
}

// The namespace a using-directive is written in (empty: the compilation unit),
// where its name is looked up first. `global::` starts at the root.
std::string_view written_in(const FileRecord& importer, std::uint32_t row, std::string_view& spec) {
    if (spec.starts_with("global::")) {
        spec.remove_prefix(8);
        return {};
    }
    const auto& facts = importer.surface();
    const auto scope = importer.import_scopes[row];
    return scope == extract::kNone ? std::string_view{}
                                   : facts.str(facts.defs.qualified_name[scope]);
}

bool encloses(const extract::FileFacts& facts, std::uint32_t outer, std::uint32_t inner) {
    for (auto row = inner; row != extract::kNone; row = facts.defs.parent[row]) {
        if (row == outer) {
            return true;
        }
    }
    return false;
}

std::vector<SymRef> types_named(Workspace& ws, const FileRecord& importer,
                                const std::string& qualified, RefContext context) {
    std::vector<SymRef> out;
    const auto sid = ws.strings.find(qualified);
    if (!sid) {
        return out;
    }
    for (const auto& entry : ws.names.by_qname(*sid)) {
        ++ws.candidates_examined;
        const bool seen = // `file class Row` is its file's
            !ws.file_local(entry) || &ws.records[entry.ref.file] == &importer;
        if (entry.family == importer.family && entry.global && entry.kind != DefKind::module &&
            accepts(RefContext::type, entry.kind) && accepts(context, entry.kind) && seen) {
            out.push_back(entry.ref);
        }
    }
    return out;
}

} // namespace

std::vector<SymRef> csharp_alias_declarations(Workspace& ws, const FileRecord& importer,
                                              std::uint32_t row, Sid name) {
    const auto& facts = importer.surface();
    auto spec = facts.str(facts.imports.spec[row]);
    auto qualifier = written_in(importer, row, spec);
    for (;;) {
        const auto candidate = qualify(qualifier, spec);
        std::vector<SymRef> found;
        for (const auto& entry : ws.names.by_name(name)) {
            ws.candidates_examined.step();
            if (entry.family == importer.family && entry.global &&
                accepts(RefContext::type, entry.kind) &&
                ws.records[entry.ref.file].declares_import(candidate, entry.ref.def)) {
                found.push_back(entry.ref);
            }
        }
        if (!found.empty() || qualifier.empty()) {
            return found;
        }
        qualifier = parent_namespace(qualifier);
    }
}

bool bound_by_import(Workspace& ws, FileId file, std::string_view path, std::uint32_t enclosing,
                     FlatSet<Sid>& consulted) {
    if (path.empty()) {
        return false;
    }
    const auto first = ws.strings.intern(path.substr(0, path.find('.')));
    if (file != ws.asking) { // else its own save asks again, and each new part of `Shop` need not
        consulted.insert(first);
    }
    const auto& record = ws.records[file];
    return std::ranges::any_of(record.imports_by_name.find(first), [&](std::uint32_t row) {
        const auto scope =
            record.import_scopes.empty() ? extract::kNone : record.import_scopes[row];
        return scope == extract::kNone || encloses(record.surface(), scope, enclosing);
    });
}

ImportResolution resolve_csharp_alias(Workspace& ws, const FileRecord& importer,
                                      std::uint32_t row) {
    ImportResolution out;
    const auto spec = importer.surface().str(importer.surface().imports.spec[row]);
    const auto last = spec.find_last_of(".:");
    out.original = last == std::string_view::npos ? spec : spec.substr(last + 1);
    out.declaring_only = true;
    const auto name = ws.strings.intern(out.original);
    for (const auto ref : csharp_alias_declarations(ws, importer, row, name)) {
        if (std::ranges::find(out.targets, ref.file) == out.targets.end()) {
            out.targets.push_back(ref.file);
        }
    }
    out.external = out.targets.empty();
    return out;
}

ImportResolution resolve_csharp_namespace(Workspace& ws, const FileRecord& importer,
                                          std::uint32_t row) {
    ImportResolution out;
    out.wildcard = true;
    auto spec = importer.surface().str(importer.surface().imports.spec[row]);
    auto qualifier = written_in(importer, row, spec);
    for (;;) {
        out.original = qualify(qualifier, spec);
        if (const auto sid = ws.strings.find(out.original)) {
            for (const auto& entry : ws.names.by_qname(*sid)) {
                ws.candidates_examined.step();
                if (entry.family == importer.family && entry.kind == DefKind::module &&
                    std::ranges::find(out.targets, entry.ref.file) == out.targets.end()) {
                    out.targets.push_back(entry.ref.file);
                }
            }
        }
        if (!out.targets.empty() || qualifier.empty()) {
            out.external = out.targets.empty();
            return out;
        }
        qualifier = parent_namespace(qualifier);
    }
}

bool csharp_outside_namespace(const extract::FileFacts& facts, std::uint32_t def,
                              std::uint32_t enclosing) {
    const auto here = namespace_around(facts, enclosing);
    return here != extract::kNone && namespace_around(facts, facts.defs.parent[def]) != here &&
           facts.defs.visibility[def] != extract::Visibility::file;
}

CSharpProjects::Kin csharp_kin(Workspace& ws, FileId file, FileId other) {
    if (file == other) {
        return CSharpProjects::Kin::own;
    }
    const auto compiled_by = [&](FileId of) {
        const auto [it, added] = ws.csharp_answers.compiled_by.try_emplace(of);
        if (added) {
            it->second = ws.csharp.compiled_by(ws.files.path(of));
        }
        return it->second;
    };
    const auto here = compiled_by(file);
    const auto there = compiled_by(other);
    const auto [it, added] =
        ws.csharp_answers.kin.try_emplace((std::uint64_t{here} << 32U) | there);
    if (added) {
        it->second = ws.csharp.kin(here, there);
    }
    return it->second;
}

bool in_parts(const FileRecord& r, std::uint32_t def) {
    return r.language == "swift" || (r.language == "csharp" && (r.surface().defs.modifiers[def] &
                                                                extract::modifier::partial) != 0);
}

bool parts_of_one(Workspace& ws, SymRef a, SymRef b) {
    const auto& one = ws.records[a.file];
    const auto& two = ws.records[b.file];
    const auto words = one.surface().defs.modifiers[a.def] & two.surface().defs.modifiers[b.def];
    if ((words & extract::modifier::partial) == 0 || one.language != two.language ||
        one.def_qname[a.def] != two.def_qname[b.def] ||
        one.surface().parameters_of(a.def) != two.surface().parameters_of(b.def)) {
        return false;
    }
    const auto kin = csharp_kin(ws, a.file, b.file);
    return kin != CSharpProjects::Kin::none && kin != CSharpProjects::Kin::linked;
}

bool of_another_class(Workspace& ws, SymRef cls, SymRef member, FlatSet<Sid>& consulted) {
    const auto& here = ws.records[cls.file];
    const auto& there = ws.records[member.file];
    const auto in = there.surface().defs.parent[member.def];
    if (here.language != "csharp" || in == extract::kNone || SymRef{member.file, in} == cls ||
        !extract::names_type(here.surface().defs.kind[cls.def]) ||
        there.def_qname[in] != here.def_qname[cls.def]) {
        return false;
    }
    consulted.insert(here.def_name[cls.def]); // told when that one is a part of it, or no more
    return !parts_of_one(ws, cls, {member.file, in});
}

bool csharp_either(Workspace& ws, FileId file, std::vector<SymRef>& found,
                   FlatSet<Sid>& consulted) {
    const auto own = std::ranges::find(found, file, &SymRef::file);
    if (found.size() < 2 || own == found.end()) {
        return false;
    }
    const auto& record = ws.records[file];
    const auto of = record.surface().defs.parent[own->def];
    const auto beside = [&](std::uint32_t row) {
        return of_another_class(ws, {file, row}, *own, consulted);
    };
    if (of == extract::kNone ||
        std::ranges::none_of(record.by_name.find(record.def_name[of]), beside)) {
        return false;
    }
    const auto unrelated = [&](SymRef ref) {
        return csharp_kin(ws, file, ref.file) == CSharpProjects::Kin::none;
    };
    const bool either = std::ranges::any_of(found, [&](SymRef ref) {
        return ref.file != file && !unrelated(ref) &&
               of_another_class(ws, {file, of}, ref, consulted);
    });
    if (either) {
        std::erase_if(found, unrelated);
    }
    return either;
}

bool csharp_nearest(Workspace& ws, FileId file, std::vector<SymRef>& found) {
    using Kin = CSharpProjects::Kin;
    const auto spaceless = [&](SymRef ref) {
        return csharp_global(ws.records[ref.file].surface(), ref.def);
    };
    if (found.empty() || (found.size() == 1 && !spaceless(found.front()))) {
        return true;
    }
    const auto kin = [&](SymRef ref) { return csharp_kin(ws, file, ref.file); };
    const auto best = std::ranges::max(found | std::views::transform(kin));
    if (best >= Kin::linked) {
        std::erase_if(found, [&](SymRef ref) { return kin(ref) < best; });
        return true;
    }
    std::erase_if(found, [&](SymRef ref) { return spaceless(ref) && kin(ref) == Kin::none; });
    return std::ranges::none_of(found, spaceless);
}

bool csharp_global(const extract::FileFacts& facts, std::uint32_t def) {
    while (def != extract::kNone && facts.defs.kind[def] != DefKind::module) {
        def = facts.defs.parent[def];
    }
    return def == extract::kNone;
}

/// Of `all` that a base may name, each in a scope and a project of its own: the only one.
static Outcome of_any_scope(Workspace& ws, FileId file, std::vector<SymRef> all) {
    using Kin = CSharpProjects::Kin;
    const auto kin = [&](SymRef ref) { return csharp_kin(ws, file, ref.file); };
    if (std::ranges::any_of(all, [&](SymRef ref) { return kin(ref) >= Kin::linked; })) {
        std::erase_if(all, [&](SymRef ref) { return kin(ref) == Kin::none; });
    }
    auto o = Outcome::of(std::move(all), graph::Provenance::resolved);
    if (!o.certain()) {
        return o;
    }
    auto one = o.targets;
    if (csharp_nearest(ws, file, one)) {
        return one.empty() ? Outcome{} : o;
    }
    o = Outcome::of(std::move(one), graph::Provenance::heuristic);
    o.demote();
    return o;
}

Outcome csharp_visible_type(Workspace& ws, FileId file, std::string_view name, RefContext context,
                            std::uint32_t enclosing, std::optional<std::string_view> before,
                            std::optional<SymRef> heir) {
    if (context == RefContext::call) {
        return {}; // `Foo()` calls a method; only `new Foo()` names a type
    }
    const auto& importer = ws.records[file];
    const auto& facts = importer.surface();
    auto scope = enclosing;
    while (scope != extract::kNone && facts.defs.kind[scope] != DefKind::module) {
        scope = facts.defs.parent[scope];
    }
    auto space =
        scope == extract::kNone ? std::string_view{} : facts.str(facts.defs.qualified_name[scope]);
    const auto named = [&](std::string_view in) {
        auto types = types_named(ws, importer, qualify(in, name), context);
        std::erase_if(types, [&](SymRef type) {
            return heir && (type == *heir || parts_of_one(ws, *heir, type));
        });
        return types;
    };
    const auto used = [&] { // by the usings of `space`
        std::vector<SymRef> found;
        for (const auto row : importer.wildcard_imports) {
            const auto in = importer.import_scopes[row];
            const bool here = in == extract::kNone
                                  ? space.empty()
                                  : facts.str(facts.defs.qualified_name[in]) == space &&
                                        encloses(facts, in, enclosing);
            if (here && !importer.imports[row].external) {
                const auto types = named(importer.imports[row].original);
                found.insert(found.end(), types.begin(), types.end());
            }
        }
        return found;
    };
    if (heir) {
        // Given as many types as the base is, which no fact says, none of a scope further out and
        // of a referenced project is hidden.
        std::vector<SymRef> all;
        do {
            for (const auto& types : {named(space), used()}) {
                all.insert(all.end(), types.begin(), types.end());
            }
        } while (!std::exchange(space, parent_namespace(space)).empty());
        return of_any_scope(ws, file, std::move(all));
    }
    // Each enclosing namespace outward: its own types hide those of the
    // namespaces its using-directives name.
    while (space != before) {
        auto found = named(space);
        std::vector<SymRef> guess;
        if (!csharp_nearest(ws, file, found)) {
            guess = std::exchange(found, {}); // unless a using of this scope shows one
        }
        if (found.empty()) {
            found = used();
            csharp_nearest(ws, file, found);
        }
        if (found.empty() && !guess.empty()) {
            auto o = Outcome::of(std::move(guess), graph::Provenance::heuristic);
            o.demote();
            return o;
        }
        if (!found.empty() || space.empty()) {
            return Outcome::of(std::move(found), graph::Provenance::resolved);
        }
        space = parent_namespace(space);
    }
    return {};
}

} // namespace ulsp::analysis::resolve::detail

namespace ulsp::analysis::resolve {

// `Alias.Member` where `using Alias = Some.Type;`: the member of the type it names.
Outcome Lookup::csharp_alias_member(Sid receiver_sid, std::string_view receiver,
                                    std::string_view name, extract::RefContext context,
                                    std::uint32_t enclosing) {
    if (self_.imports_by_name.find(receiver_sid).empty()) {
        return {}; // a type by its own name: an instance, or the type itself
    }
    auto alias = imported(receiver_sid, receiver, extract::RefContext::type, enclosing);
    if (!alias.found()) {
        return alias;
    }
    std::vector<SymRef> found;
    for (const auto owner : alias.targets) {
        auto members = member_of(owner, name, context, 0, true);
        found.insert(found.end(), members.begin(), members.end());
    }
    auto result = Outcome::of(std::move(found), alias.provenance);
    if (result.kind == Outcome::Kind::none) {
        result.kind = Outcome::Kind::parked;
    } else if (alias.kind == Outcome::Kind::candidates && result.certain()) {
        // One surviving member cannot disambiguate the alias's owner.
        result.demote();
    }
    return result;
}

} // namespace ulsp::analysis::resolve
