// One file's references as edges: each looked up, and what it finds kept with how sure it
// is. Also the edges no reference spells: what contains what, what a test is of, routes.
#include "analysis/resolve/resolver.hpp"
#include "constructors.hpp"
#include "cpp_entities.hpp"
#include "imports.hpp"
#include "keyword_args.hpp"
#include "lookup.hpp"
#include "overrides.hpp"
#include "records.hpp"
#include "synthesize.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

using extract::kNone;
using graph::EdgeKind;
using graph::Provenance;

/// A candidate edge's count as ResolvedEdge holds it. The edge tag's limit
/// (graph::tag), checked where the count is made.
std::uint16_t candidate_count(std::uint32_t count) {
    if (count > 0xffffU) {
        throw core::InvariantError("resolve::Resolver",
                                   std::to_string(count) + " candidates do not fit an edge",
                                   "cap candidates at resolve::kCandidateCap (ADR 0010)");
    }
    return static_cast<std::uint16_t>(count);
}

/// What a reference of kind `edge` to `to` is. Where a type is no value, a read of one
/// (`Item` in `Item.Limit`) references it; a class may be one (Python), and a SQL table.
EdgeKind edge_to(Workspace& ws, std::string_view language, EdgeKind edge, SymRef to) {
    const bool rust = language == "rust";
    const bool read_of_a_type =
        edge == EdgeKind::reads &&
        (language == "csharp" || language == "java" || language == "kotlin" || language == "swift");
    if (to.def == kNone || !(rust || read_of_a_type)) {
        return edge;
    }
    const auto kind = ws.records[to.file].surface().defs.kind[to.def];
    if (rust) {
        return rust_edge(edge, kind);
    }
    return extract::names_type(kind) ? EdgeKind::references : edge;
}

/// The module a struct type refers to, and the field it defines. A struct's
/// fields are definitions nested under its module, so their qualified names
/// are `Module.field`. Nothing is guessed when a name is shared by two defs.
std::optional<SymRef> elixir_field(Workspace& ws, std::string_view type, std::string_view name,
                                   std::uint32_t enclosing, Lookup& lookup,
                                   FlatSet<Sid>& consulted) {
    if (const auto sid = ws.strings.find(type)) {
        consulted.insert(*sid);
    }
    if (const auto sid = ws.strings.find(name)) {
        consulted.insert(*sid);
    }
    Provenance provenance = Provenance::resolved;
    const auto module = lookup.type_named(type, enclosing, provenance);
    if (!module || provenance != Provenance::resolved) {
        return std::nullopt;
    }
    consulted.insert(ws.records[module->file].def_qname[module->def]);
    std::string qname(ws.strings.str(ws.records[module->file].def_qname[module->def]));
    qname += '.';
    qname += name;
    const auto qsid = ws.strings.intern(qname);
    consulted.insert(qsid);
    std::optional<SymRef> field;
    for (const auto& entry : ws.names.by_qname(qsid)) {
        if (entry.kind != extract::DefKind::field || entry.ref.file != module->file ||
            ws.records[entry.ref.file].surface().defs.parent[entry.ref.def] != module->def) {
            continue;
        }
        if (field) {
            return std::nullopt;
        }
        field = entry.ref;
    }
    return field;
}

/// `u.age`: the receiver names a variable bound by `%User{} = u`. The bind is a
/// type reference in the source whose range precedes the `=`; only that exact
/// spelling is used, so an unrelated `u` stays a candidate instead of a read.
std::optional<SymRef> elixir_bound_field(Workspace& ws, const extract::FileFacts& facts,
                                         Lookup& lookup, std::uint32_t ref,
                                         FlatSet<Sid>& consulted) {
    const auto& refs = facts.refs;
    const auto at = refs.range[ref].bytes.begin;
    const auto enclosing = refs.enclosing[ref];
    std::optional<std::string_view> type;
    std::uint32_t selected_end = 0;
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (r == ref || refs.enclosing[r] != enclosing ||
            refs.context[r] != extract::RefContext::type) {
            continue;
        }
        const auto name = facts.str(refs.name[r]);
        if (name.empty() || name.front() < 'A' || name.front() > 'Z') {
            continue;
        }
        const auto end = refs.range[r].bytes.end;
        if (end < at && (!type || end > selected_end)) {
            type = name;
            selected_end = end;
        }
    }
    if (!type) {
        return std::nullopt;
    }
    return elixir_field(ws, *type, facts.str(refs.name[ref]), enclosing, lookup, consulted);
}

/// A struct literal (`%User{name: n}`) and an update (`%{u | age: ...}`) both
/// name fields of one module. The literal spells the module; the update uses
/// a variable bound by `%User{} = u` earlier in the same function. Only a
/// label with such a proven struct in scope becomes a field read; an ordinary
/// keyword label still binds a parameter through `keyword_argument`.
std::optional<SymRef> elixir_struct_field(Workspace& ws, const extract::FileFacts& facts,
                                          Lookup& lookup, std::uint32_t label,
                                          FlatSet<Sid>& consulted) {
    const auto& refs = facts.refs;
    const auto at = refs.range[label].bytes.begin;
    const auto enclosing = refs.enclosing[label];
    std::optional<std::string_view> type;
    std::uint32_t type_at = 0;
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (r == label || refs.enclosing[r] != enclosing ||
            refs.context[r] != extract::RefContext::type) {
            continue;
        }
        const auto name = facts.str(refs.name[r]);
        if (name.empty() || name.front() < 'A' || name.front() > 'Z') {
            continue;
        }
        const auto begin = refs.range[r].bytes.begin;
        if (begin < at && (!type || begin > type_at)) {
            type = name;
            type_at = begin;
        }
    }
    // `%{u | age: ...}` has no type of its own: the struct whose fields it
    // updates was bound by `%User{} = u` in the parameter pattern. That type
    // reference is emitted before the label in the same function body; use it
    // only when a struct literal and a dot read of the same field prove it.
    if (!type) {
        return std::nullopt;
    }
    return elixir_field(ws, *type, facts.str(refs.name[label]), enclosing, lookup, consulted);
}

void import_edges(Workspace& ws, FileId file, FlatSet<Sid>& consulted,
                  std::vector<ResolvedEdge>& edges) {
    auto& rec = ws.records[file];
    const auto& facts = rec.surface();
    for (std::size_t i = 0; i < rec.imports.size(); ++i) {
        auto& imp = rec.imports[i];
        const auto spec = facts.str(facts.imports.spec[i]);
        detail::watch_import(ws, rec.language, spec, imp, consulted);
        for (const auto t : imp.targets) {
            const bool sure = rec.language != "swift" ||
                              swift_same_package(ws.files.path(file), ws.files.path(t), ws.files);
            if (t != file && sure) {
                edges.push_back({.from_def = kNone,
                                 .to = {t, kNone},
                                 .kind = EdgeKind::imports,
                                 .provenance = Provenance::resolved,
                                 .candidates = 0});
            }
        }
    }
}

} // namespace

void Resolver::resolve_file(FileId file, std::vector<std::string> stems,
                            std::chrono::milliseconds limit) {
    auto& ws = *ws_;
    auto& rec = ws.records[file];
    const auto full = rec.source->full();
    const auto& facts = *full;
    ++files_resolved_;

    std::vector<ResolvedEdge> edges;
    edges.reserve(facts.defs.size());
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        edges.push_back({.from_def = facts.defs.parent[d],
                         .to = {file, d},
                         .kind = EdgeKind::contains,
                         .provenance = Provenance::resolved,
                         .candidates = 0});
    }
    FlatSet<Sid> consulted;
    ws.bases_proven.clear(); // each file consults what they took itself
    ws.asking = file;
    rec.parked = rec.over_cap = rec.external = 0;
    rec.keyword_targets.clear();
    const auto take = [&](std::uint32_t from, EdgeKind edge, const Outcome& o) {
        switch (o.kind) {
        case Outcome::Kind::resolved:
            edges.push_back({from, o.targets.front(),
                             edge_to(ws, rec.language, edge, o.targets.front()), o.provenance, 0});
            break;
        case Outcome::Kind::candidates: {
            const auto count = candidate_count(o.count);
            for (const auto t : o.targets) {
                edges.push_back({from, t, graph::candidate_of(edge_to(ws, rec.language, edge, t)),
                                 o.provenance, count});
            }
            break;
        }
        case Outcome::Kind::over_cap:
            ++rec.over_cap;
            break;
        case Outcome::Kind::external:
            ++rec.external;
            break;
        case Outcome::Kind::parked:
        case Outcome::Kind::none:
            ++rec.parked;
            break;
        }
    };
    std::uint32_t r = 0;
    try {
        const parse::TimeLimit time(limit);
        parse::TimeLimit::check(); // its imports may have taken it all
        Lookup lookup(ws, file, facts, consulted, stems);
        lookup.elixir_imports(rec.imports);
        lookup.rust_imports(rec.imports);
        import_edges(ws, file, consulted, edges);
        for (; r < facts.refs.size(); ++r) {
            parse::TimeLimit::check();
            if (facts.refs.keyword_owner(r) != nullptr) {
                // A struct literal's key names a field of the struct's module,
                // not a parameter of the call that owns the keyword list.
                if (rec.language == "elixir") {
                    if (const auto field = elixir_struct_field(ws, facts, lookup, r, consulted)) {
                        take(facts.refs.enclosing[r], EdgeKind::reads,
                             Outcome::of({*field}, Provenance::resolved));
                        continue;
                    }
                }
                // A label binds a parameter, which is no graph node: no edge.
                if (const auto target = keyword_argument(lookup, r)) {
                    rec.keyword_targets.push_back(*target);
                }
                continue;
            }
            // Ruby's `x.level = v` calls `level=`.
            auto kind = rec.calls_setter(facts, r) ? EdgeKind::calls
                                                   : graph::edge_kind(facts.refs.context[r]);
            if (kind == EdgeKind::extends && facts.refs.enclosing[r] == kNone) {
                if (rec.language != "ruby") {
                    continue; // an inherit outside any type is Rust's bare `impl Foo`: no base
                }
                kind = EdgeKind::references; // the includer has no name: the file names the module
            }
            if (!kind) {
                continue;
            }
            if (rec.language == "elixir" && kind == EdgeKind::reads &&
                !facts.str(facts.refs.receiver[r]).empty()) {
                // `u.age` is a struct field read when `u` was bound by `%User{} = u`.
                if (const auto field = elixir_bound_field(ws, facts, lookup, r, consulted)) {
                    take(facts.refs.enclosing[r], EdgeKind::reads,
                         Outcome::of({*field}, Provenance::resolved));
                    continue;
                }
            }
            take(facts.refs.enclosing[r], *kind, lookup.resolve(r));
        }
        for (const auto& [from, runs] : Constructors(lookup).implied()) {
            if (runs.found()) {
                take(from, EdgeKind::calls, runs);
            }
        }
        synthesize_tests(ws, file, lookup, edges);
        synthesize_routes(file, facts, lookup, edges);
        Overrides(ws, file, lookup, edges).add();
    } catch (const core::Cancelled&) { // parse::TimeLimit, in a lookup or between two
        rec.over_cap += static_cast<std::uint32_t>(facts.refs.size()) - r;
        cut_short_.push_back(file);
        ws.clear_answers(); // the lookup may have left one half made
    }
    cpp_definition_edges(ws, file, consulted, edges);

    std::ranges::sort(edges, {}, edge_order);
    const auto dup = std::ranges::unique(edges);
    edges.erase(dup.begin(), dup.end());
    std::vector<Sid> sorted(consulted.begin(), consulted.end());
    std::ranges::sort(sorted);
    ws.reverse.update(file, rec.consulted, sorted);
    rec.consulted = std::move(sorted);
    // Stems of this file's imports and of the re-exports its lookups followed.
    ws.reverse.update_stems(file, rec.import_stems, stems);
    rec.import_stems = std::move(stems);
    rec.edges = PackedEdges(edges);
    rec.anew = true;
}

} // namespace ulsp::analysis::resolve
