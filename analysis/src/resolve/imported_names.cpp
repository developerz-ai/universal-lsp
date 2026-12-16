// What an import binds in the file that writes it: the definition behind an
// imported name, and behind a member of an imported module. Which files a
// spec means is imports.cpp's.
#include "imports.hpp"
#include "lookup.hpp"
#include "paths.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {
namespace {

Outcome static_import_outcome(std::vector<SymRef> members, bool external, Outcome::Kind missing) {
    auto result = Outcome::of(std::move(members), graph::Provenance::resolved);
    if (result.kind == Outcome::Kind::none) {
        result.kind = external ? Outcome::Kind::external : missing;
    } else if (external && result.certain()) {
        result.kind = Outcome::Kind::candidates;
        result.provenance = graph::Provenance::heuristic;
    }
    return result;
}

} // namespace

void index_namespace_import_scopes(FileRecord& record) {
    const bool rust = record.language == "rust";
    if (record.language != "csharp" && record.language != "php" && !rust) {
        return;
    }
    const auto& facts = record.surface();
    std::vector<std::uint32_t> namespaces;
    for (std::uint32_t row = 0; row < facts.defs.size(); ++row) {
        const auto kind = facts.defs.kind[row];
        if (kind == extract::DefKind::module ||
            (rust && (kind == extract::DefKind::function || kind == extract::DefKind::method))) {
            namespaces.push_back(row);
        }
    }
    record.import_scopes.assign(facts.imports.size(), extract::kNone);
    for (std::uint32_t i = 0; i < facts.imports.size(); ++i) {
        const auto span = facts.imports.range[i].bytes;
        for (const auto row : namespaces) {
            const auto scope = facts.defs.range[row].bytes;
            if (scope.begin <= span.begin && span.end <= scope.end) {
                record.import_scopes[i] = row;
            }
        }
    }
}

Outcome Lookup::imported(Sid name, std::string_view text, extract::RefContext context,
                         std::uint32_t enclosing) {
    std::vector<std::uint32_t> held;
    const auto rows = imports_in_view(name, enclosing, held);
    auto scope = extract::kNone;
    const bool scoped = !self_.import_scopes.empty() && self_.language != "rust";
    const auto in_scope = [&](std::uint32_t row) {
        return !scoped || self_.import_scopes[row] == scope;
    };
    if (!rows.empty() && scoped) {
        const auto& defs = self_.surface().defs;
        for (auto row = enclosing; row != extract::kNone; row = defs.parent[row]) {
            if (defs.kind[row] == extract::DefKind::module) {
                scope = row;
                if (self_.language == "php" || std::ranges::any_of(rows, in_scope)) {
                    break;
                }
                scope = extract::kNone;
            }
        }
    }
    std::vector<SymRef> members;
    bool external_static = false;
    bool named_static = false;
    const bool java_call = self_.language == "java" && context == extract::RefContext::call;
    if (std::ranges::any_of(rows, in_scope)) {
        for (const auto i : rows) {
            if (!in_scope(i)) {
                continue;
            }
            ImportResolution one;
            const auto& imp = import_of(i, text, one);
            const auto spec = self_.surface().str(self_.surface().imports.spec[i]);
            if (self_.language == "java" && spec.starts_with("static ")) {
                named_static = true;
                if (imp.external) {
                    external_static = true;
                } else {
                    const auto type = spec.substr(7, spec.rfind('.') - 7);
                    const auto matching = java_static_members(imp.targets, type, text, context);
                    members.insert(members.end(), matching.begin(), matching.end());
                }
                continue;
            }
            if (imp.external) {
                Outcome o;
                o.kind = Outcome::Kind::external;
                return o;
            }
            if (imp.declaring_only && self_.language == "csharp") {
                auto matches =
                    detail::csharp_alias_declarations(ws_, self_, i, consult(imp.original));
                std::erase_if(matches, [&](SymRef ref) {
                    return !accepts(context, rec(ref.file).surface().defs.kind[ref.def]);
                });
                if (!matches.empty()) {
                    return Outcome::of(std::move(matches), graph::Provenance::resolved);
                }
                continue;
            }
            if (imp.declaring_only) {
                const auto declared = consult(imp.original);
                std::vector<SymRef> found;
                for (const auto file : imp.targets) {
                    const auto& target = rec(file);
                    for (const auto row : target.by_name.find(declared)) {
                        ++ws_.candidates_examined;
                        if (accepts(context, target.surface().defs.kind[row]) &&
                            (!spec.starts_with("static ") || target.is_static(row)) &&
                            target.declares_import(spec, row)) {
                            found.push_back({file, row});
                        }
                    }
                }
                if (!found.empty()) {
                    return Outcome::of(std::move(found), graph::Provenance::resolved);
                }
                continue;
            }
            // A Swift import binds its module, whichever declaration it shows.
            const bool renamed = !imp.original.empty() && self_.language != "swift";
            auto o = in_exports(imp.targets, renamed ? imp.original : text, context);
            if (o.kind != Outcome::Kind::none) {
                if (rows.size() > 1 && self_.language == "rust" &&
                    self_.import_scopes[i] != extract::kNone) {
                    o.demote(); // two blocks of one function, each its own `use`
                }
                return o;
            }
        }
        // Calls can pass to on-demand imports when named imports are inapplicable.
        // The extracted call facts do not prove applicability.
        if (!java_call || !named_static) {
            return static_import_outcome(std::move(members), external_static,
                                         Outcome::Kind::parked);
        }
    }
    if (self_.language == "csharp") {
        return detail::csharp_visible_type(ws_, self_, text, context, enclosing);
    }
    const auto named_members = members.size();
    std::vector<FileId> wild;
    for (const auto i : self_.wildcard_imports) {
        const auto& imp = self_.imports[i];
        if ((self_.language == "java" || self_.language == "kotlin") && !imp.original.empty()) {
            const auto spec = self_.surface().str(self_.surface().imports.spec[i]);
            if (self_.language == "java" && spec.starts_with("static ")) {
                external_static = external_static || (java_call && imp.external);
                auto on_demand = java_static_members(imp.targets, imp.original, text, context);
                remove_shadowed_java_imports(std::span(members).first(named_members), on_demand);
                members.insert(members.end(), on_demand.begin(), on_demand.end());
                continue;
            }
            if (named_static) {
                continue;
            }
            const auto request = imp.original + "." + std::string(text);
            for (const auto file : imp.targets) {
                const auto& target = rec(file);
                for (const auto row : target.by_name.find(name)) {
                    ++ws_.candidates_examined;
                    const auto kind = target.surface().defs.kind[row];
                    const bool imported =
                        self_.language != "java" || accepts(extract::RefContext::type, kind);
                    if (imported && accepts(context, kind) &&
                        target.declares_import(request, row)) {
                        members.push_back({file, row});
                    }
                }
            }
        } else if (!named_static) {
            wild.insert(wild.end(), imp.targets.begin(), imp.targets.end());
        }
    }
    if (named_static || external_static) {
        const auto missing = named_static ? Outcome::Kind::parked : Outcome::Kind::none;
        return static_import_outcome(std::move(members), external_static, missing);
    }
    auto exported = in_exports(wild, text, context);
    if (members.empty() || exported.kind == Outcome::Kind::over_cap) {
        return exported;
    }
    members.insert(members.end(), exported.targets.begin(), exported.targets.end());
    return Outcome::of(std::move(members), graph::Provenance::resolved);
}

Outcome Lookup::imported_member(Sid receiver, std::string_view name, extract::RefContext context,
                                std::uint32_t enclosing) {
    std::vector<std::uint32_t> held;
    for (const auto row : imports_in_view(receiver, enclosing, held)) {
        ImportResolution one;
        const auto& imp = import_of(row, ws_.strings.str(receiver), one);
        if (imp.external) {
            Outcome out;
            out.kind = Outcome::Kind::external;
            return out;
        }
        if (self_.language == "swift" && !imp.original.empty() && imp.original != name) {
            continue; // `import struct Geometry.Circle` shows no `Geometry.Square`
        }
        if (auto out = in_exports(imp.targets, name, context); out.found()) {
            return out;
        }
    }
    return {};
}

} // namespace ulsp::analysis::resolve
