// One file's references as edges: each looked up, and what it finds kept with how sure it
// is. Also the edges no reference spells: what contains what, what a test is of, routes.
#include "analysis/extract/type_hints.hpp"
#include "analysis/resolve/resolver.hpp"
#include "constructors.hpp"
#include "cpp_entities.hpp"
#include "imports.hpp"
#include "keyword_args.hpp"
#include "lookup.hpp"
#include "overrides.hpp"
#include "proven_refs.hpp"
#include "providers.hpp"
#include "python_uses.hpp"
#include "records.hpp"
#include "shared_packages.hpp"
#include "synthesize.hpp"
#include "type_guards.hpp"

#include <algorithm>
#include <cstddef>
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
/// (`Item` in `Item.Limit`) references it; a class may be one (Python), and a SQL table. What C++
/// writes behind a constructor's `:` is a field, or a type (Lookup::cpp_initialized), which is
/// called there as `Shape(1)` calls it. In JavaScript a function makes what `new Box()` is, what a
/// variable or a field holds is read, and so is a base that is a value: which class that is, and
/// what it has, is not known.
EdgeKind edge_to(Workspace& ws, const FileRecord& from, std::string_view name, EdgeKind edge,
                 SymRef to) {
    const std::string_view language = from.language;
    if (const auto other = through_accessor(from, ws.records[to.file], to.def, name, edge);
        other != edge) {
        return other;
    }
    const bool rust = language == "rust";
    const bool read_of_a_type =
        edge == EdgeKind::reads &&
        (language == "csharp" || language == "java" || language == "kotlin" || language == "swift");
    const bool initialized = edge == EdgeKind::writes && language == "cpp";
    const bool made = edge == EdgeKind::instantiates;
    const bool built_on =
        edge == EdgeKind::extends && from.unseen_names == extract::UnseenNames::es_module;
    if (to.def == kNone || !(rust || read_of_a_type || initialized || made || built_on)) {
        return edge;
    }
    const auto kind = ws.records[to.file].surface().defs.kind[to.def];
    if (rust) {
        return rust_edge(edge, kind);
    }
    if (made || built_on) {
        const bool makes = made && kind == extract::DefKind::function;
        return makes || extract::names_type(kind) ? edge : EdgeKind::reads;
    }
    const auto of_a_type = initialized ? EdgeKind::calls : EdgeKind::references;
    return extract::names_type(kind) ? of_a_type : edge;
}

/// The call that has a framework run what a reference of extract::kRun calls: at the same word, or
/// in front of it and given the instance (plugin.lua `runs`). Asked in the order of the
/// references: what one call is given may be a list of thousands.
class RunBy {
public:
    RunBy(const extract::FileFacts& facts, const std::vector<plugin::RunRule>& runs)
        : facts_(facts), runs_(runs) {}

    std::optional<std::uint32_t> of(std::uint32_t run) {
        const auto& refs = facts_.refs;
        const auto method = facts_.str(refs.name[run]);
        for (auto r = run; r-- > 0;) {
            if (r == last_ && facts_.str(refs.name[r]) == method) {
                last_ = run; // no call between the two is given anything
                return by_;
            }
            if (refs.context[r] != extract::RefContext::call) {
                continue;
            }
            const auto word = facts_.str(refs.name[r]);
            const bool here = refs.range[r].bytes == refs.range[run].bytes;
            for (const auto& rule : runs_) {
                if (rule.method != method) {
                    continue;
                }
                if (has(rule.given, word)) {
                    last_ = run;
                    by_ = r;
                    return r;
                }
                if (here && has(rule.calls, word)) {
                    return r;
                }
            }
        }
        return std::nullopt;
    }

private:
    static bool has(const std::vector<std::string>& words, std::string_view word) {
        return std::ranges::find(words, word) != words.end();
    }

    const extract::FileFacts& facts_;
    const std::vector<plugin::RunRule>& runs_;
    std::uint32_t last_ = kNone; // the last that a call was given, `by_`
    std::uint32_t by_ = kNone;
};

/// `run`, what a framework runs where `called` is what the word there names: nothing where the
/// class has a method of that name itself, whose body says what it runs; and no more than a guess
/// where another has it, what the class is built on or who is given the instance.
void leave_to_its_own(Workspace& ws, const Outcome& called, Outcome& run) {
    const auto own = called.definition();
    if (!own) {
        return;
    }
    const auto owner = [&](SymRef method) {
        const auto& there = ws.records[method.file];
        const auto parent = there.surface().defs.parent[method.def];
        return parent == kNone ? std::nullopt : std::optional(there.def_qname[parent]);
    };
    if (owner(*own) && owner(*own) == owner(run.targets.front())) {
        run = Outcome{};
    } else {
        run.demote();
    }
}

/// `delegate :total, to: :cart` calls the `total` of another object: `o` without `self`, the method
/// it makes, unless that is proven to be the one.
void leave_out(SymRef self, Outcome& o) {
    if (o.found() && !o.certain() && std::erase(o.targets, self) != 0) {
        o.count = static_cast<std::uint32_t>(o.targets.size());
        o.kind = o.targets.empty() ? Outcome::Kind::parked : o.kind;
    }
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
            const bool sure = !imp.perhaps &&
                              (rec.language != "swift" ||
                               ws.files.swift_home(file).package == ws.files.swift_home(t).package);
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

/// Whether definition `scope` has the base that a reference in it names. No type of the file has
/// `Shop` of Rust's `impl Shop for u32` or Swift's `extension Int: Shop`, nor `Till` of `export
/// default class extends Till {}`, and in Rust no module and no function has one: there it is a use
/// of the name as any other.
bool has_a_base(const extract::FileFacts& facts, std::uint32_t scope) {
    return scope != kNone &&
           (facts.language != "rust" || extract::names_type(facts.defs.kind[scope]));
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
    ws.written_here.clear();
    if (constexpr std::size_t most = 1U << 16U; ws.python_names.size() > most) {
        ws.python_names.clear(); // most were the names of files that are done
    }
    ws.asking = ws.speaker = file;
    ++ws.turn;
    rec.parked = rec.over_cap = rec.external = 0;
    forget_labels(ws, file);
    rec.trusted_refs.clear();
    const auto take = [&](std::uint32_t from, EdgeKind edge, const Outcome& o,
                          std::string_view name = {}) {
        switch (o.kind) {
        case Outcome::Kind::resolved:
            edges.push_back({from, o.targets.front(),
                             edge_to(ws, rec, name, edge, o.targets.front()), o.provenance, 0});
            break;
        case Outcome::Kind::candidates: {
            const auto count = candidate_count(o.count);
            for (const auto t : o.targets) {
                edges.push_back({from, t, graph::candidate_of(edge_to(ws, rec, name, edge, t)),
                                 o.closed ? Provenance::resolved : o.provenance, count});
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
    const TableReads::For noted(ws.names.reads, file);
    ProvenRefs proven(ws, facts, rec.attribute_suffix);
    std::uint32_t r = 0;
    try {
        const parse::TimeLimit time(limit);
        parse::TimeLimit::check(); // its imports may have taken it all
        Lookup lookup(ws, file, facts, consulted, stems);
        lookup.elixir_imports(rec.imports);
        lookup.rust_imports(rec.imports);
        import_edges(ws, file, consulted, edges);
        RunBy run_by(facts, rules_of(ws, rec.language).runs);
        const bool script = rec.unseen_names == extract::UnseenNames::es_module;
        TypeGuards guards(lookup);
        for (; r < facts.refs.size(); ++r) {
            parse::TimeLimit::check();
            if (facts.refs.keyword_owner(r) != nullptr) {
                // A label binds a parameter, which is no graph node: no edge.
                if (const auto target = keyword_argument(lookup, r)) {
                    rec.keyword_targets.push_back(*target);
                    if (target->callee.file != file) {
                        ws.labelled[target->callee.file].insert(file);
                    }
                }
                continue;
            }
            // Ruby's `x.level = v` calls `level=`.
            auto kind = rec.calls_setter(facts, r) ? EdgeKind::calls
                                                   : graph::edge_kind(facts.refs.context[r]);
            if (kind == EdgeKind::extends && !has_a_base(facts, facts.refs.enclosing[r])) {
                kind = EdgeKind::references;
            }
            if (!kind) {
                continue;
            }
            ws.on_trust = false;
            auto o = script ? guards.narrowed(r, lookup.resolve(r)) : lookup.resolve(r);
            if (rec.language == "python" && !o.found()) {
                if (auto value = PythonUses(lookup).value(r); value.found()) {
                    o = std::move(value);
                    // A base that is a value is no class of ours: it is read.
                    kind = kind == EdgeKind::extends ? EdgeKind::reads : kind;
                }
            }
            if (rec.language == "python") {
                o = PythonUses(lookup).annotated(std::move(o), r);
            }
            if (o.found() && facts.str(facts.refs.receiver[r]).starts_with(extract::kRun)) {
                if (const auto by = run_by.of(r)) {
                    leave_to_its_own(ws, lookup.resolve(*by), o);
                }
            }
            if (const auto from = facts.refs.enclosing[r];
                rec.language == "ruby" && from != kNone &&
                facts.defs.name_range[from].bytes == facts.refs.range[r].bytes) {
                leave_out({file, from}, o);
            }
            take(facts.refs.enclosing[r], *kind, o, facts.str(facts.refs.name[r]));
            proven.add(r, o);
            if (ws.on_trust && o.certain()) {
                rec.trusted_refs.push_back(r);
            }
        }
        for (const auto& [from, runs] : Constructors(lookup).implied()) {
            if (runs.found()) {
                take(from, EdgeKind::calls, runs);
                proven.add_unsaid(from, runs);
            }
        }
        for (const auto& [from, given] : Providers(lookup).to_all()) {
            take(from, EdgeKind::calls, given);
            proven.add_unsaid(from, given);
        }
        synthesize_tests(ws, file, lookup, edges);
        synthesize_routes(file, facts, lookup, edges);
        Overrides(ws, file, lookup, edges).add();
    } catch (const core::Cancelled&) { // parse::TimeLimit, in a lookup or between two
        rec.over_cap += static_cast<std::uint32_t>(facts.refs.size()) - r;
        cut_short_.push_back(file);
        ws.clear_answers(); // the lookup may have left one half made
        ws.names.reads.drop(file);
    }
    rec.proven_refs = proven.apart();
    cpp_definition_edges(ws, file, consulted, edges);

    std::ranges::sort(edges, {}, edge_order);
    const auto dup = std::ranges::unique(edges);
    edges.erase(dup.begin(), dup.end());
    std::vector<Sid> sorted(consulted.begin(), consulted.end());
    std::ranges::sort(sorted);
    if (c_family(rec.language)) {
        ws.names.reads.drop(file);
    } else {
        ws.names.reads.check(file, ws.files.path(file), sorted, ws.strings);
    }
    ws.reverse.update(file, rec.consulted, sorted);
    rec.consulted = std::move(sorted);
    // Stems of this file's imports and of the re-exports its lookups followed.
    ws.reverse.update_stems(file, rec.import_stems, stems);
    rec.import_stems = std::move(stems);
    rec.edges = PackedEdges(edges);
    rec.anew = true;
}

} // namespace ulsp::analysis::resolve
