#include "engine/index/callers.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "engine/index/queries.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::extract::FileFacts;
using analysis::extract::RefContext;
using analysis::graph::EdgeKind;
using analysis::graph::is_call;
using analysis::graph::NodeKind;
using analysis::index::SymbolTable;

bool runs(NodeKind kind) {
    const auto def = analysis::graph::def_kind(kind);
    return def && analysis::extract::callable(*def);
}

bool is_type(NodeKind kind) {
    const auto def = analysis::graph::def_kind(kind);
    return def && analysis::extract::names_type(*def);
}

/// The type row `row` is a constructor of; kNoRow for anything else.
Row constructed(const IndexSnapshot& snap, Row row) {
    const auto& t = snap.symbols();
    const Row type = t.parent[row];
    if (!runs(t.kind[row]) || type == SymbolTable::kNoRow || !is_type(t.kind[type])) {
        return SymbolTable::kNoRow;
    }
    const auto* language = snap.languages().find(t.language(row));
    return language != nullptr && language->constructs(t.name(row), t.name(type))
               ? type
               : SymbolTable::kNoRow;
}

/// The same of a node: `Till::Till(int n) {}` stands outside its class, its declaration
/// in it.
std::uint32_t constructed_type(const IndexSnapshot& snap, std::uint32_t node) {
    const auto& g = snap.graph();
    const Row row = g.ref(node).row;
    if (row == kNoIndex || !runs(snap.symbols().kind[row])) {
        return kNoIndex;
    }
    for (const auto twin : g.entity(node)) {
        if (const Row type = constructed(snap, g.ref(twin).row); type != SymbolTable::kNoRow) {
            return snap.row_node(type);
        }
    }
    return kNoIndex;
}

/// `a::Box<T>::~Box` declared in `a::Box<T>`: what stands before the name; "" for nothing.
std::string_view scope_of(std::string_view qualified, std::string_view name) {
    if (!qualified.ends_with(name)) {
        return {};
    }
    qualified.remove_suffix(name.size());
    return qualified.substr(0, qualified.find_last_not_of(".:") + 1);
}

bool has_members(const IndexSnapshot& snap, Row type) {
    return std::ranges::any_of(snap.rows_of_file(snap.row_file(type)),
                               [&](Row r) { return snap.symbols().parent[r] == type; });
}

/// The type called `qualified` that a definition in file `file` outside it is of.
Row type_called(const IndexSnapshot& snap, std::string_view qualified, std::string_view language,
                std::uint32_t file) {
    const auto& t = snap.symbols();
    std::vector<Row> found;
    for (const Row row : snap.exact(last_part(template_part(qualified)))) {
        if (is_type(t.kind[row]) && t.qualified_name(row) == qualified &&
            speech(t.language(row)) == speech(language)) {
            found.push_back(row);
        }
    }
    const auto here = [&](Row row) { return snap.row_file(row) == file; };
    if (std::ranges::any_of(found, here)) {
        std::erase_if(found, [&](Row row) { return !here(row); });
    }
    if (found.size() > 1) { // `class Gate;` declares what another line defines
        std::erase_if(found, [&](Row row) { return !has_members(snap, row); });
    }
    return found.size() == 1 ? found.front() : SymbolTable::kNoRow;
}

/// The names imports give one symbol, file by file.
class Aliases {
public:
    Aliases(const IndexSnapshot& snap, Row target)
        : snap_(snap), name_(snap.symbols().name(target)), file_(snap.row_file(target)) {}

    /// Whether reference `ref` of `file` is the symbol by another name.
    bool at(std::uint32_t file, const FileFacts& facts, std::uint32_t ref) {
        const auto name = facts.str(facts.refs.name[ref]);
        const auto receiver = facts.str(facts.refs.receiver[ref]);
        if (name == name_ || !(receiver.empty() || receiver == analysis::extract::kLeftOperand)) {
            return false; // `shop.start()` is a member's name, which no import gives
        }
        if (file == file_ && files_are_modules(facts.language)) {
            return false; // `from shop import Till as Base` beside `class Till(Base)`
        }
        return binds(file, name, most_hops);
    }

private:
    /// A barrel of a barrel: further than that nobody hands a name on.
    static constexpr int most_hops = 3;

    /// Whether an import of `file` binds `name` to the symbol. That it reaches the symbol
    /// from there an edge has said; this says by which name.
    bool binds(std::uint32_t file, std::string_view name, int hops) {
        if (hops == 0 || snap_.files()[file]->is_config()) {
            return false;
        }
        // Once: a package that hands on what a hundred files import is asked by each of them.
        const auto [known, fresh] = known_.try_emplace({file, hops, name}, false);
        if (fresh) {
            known->second = binds_anew(file, name, hops);
        }
        return known->second;
    }

    bool binds_anew(std::uint32_t file, std::string_view name, int hops) {
        const Extracted& held = *snap_.files()[file]->extracted;
        // The last one hands nothing on: it binds the name itself, and most have no such word.
        if (hops == 1 && !analysis::extract::may_have(held.beside().words, name)) {
            return false;
        }
        const auto& facts = held.surface();
        const auto& imports = facts.imports;
        bool passes = false; // `export * from './till'`
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            passes = passes || (imports.reexport[i] != 0 && imports.bound_count[i] == 0);
            for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
                const auto bound = facts.str(imports.bound_names[imports.first_bound[i] + k]);
                passes = passes || bound == "*";
                if (bound != name) {
                    continue;
                }
                const auto taken = facts.str(imports.exported_names[imports.first_bound[i] + k]);
                const auto called = taken.empty() || taken == analysis::extract::kWholeModule
                                        ? taken_from(facts.str(imports.spec[i]), bound)
                                        : taken;
                if (called == name_ || handed_on(file, called, hops)) {
                    return true;
                }
            }
        }
        return passes && handed_on(file, name, hops); // of every import, so once
    }

    /// Whether a file that `file` imports binds `name` to the symbol.
    bool handed_on(std::uint32_t file, std::string_view name, int hops) {
        const auto out = snap_.graph().out(snap_.file_node(file));
        return std::ranges::any_of(out, [&](const QueryEdge& e) {
            const NodeRef& to = snap_.graph().ref(e.node);
            return e.kind == EdgeKind::imports && to.row == kNoIndex && to.file != file &&
                   binds(to.file, name, hops - 1);
        });
    }

    const IndexSnapshot& snap_;
    std::string_view name_;
    std::uint32_t file_; // that declares it
    std::map<std::tuple<std::uint32_t, int, std::string_view>, bool> known_;
};

/// The references `wanted(file, facts, ref)` takes in the code `edges` to `target` come from,
/// a call's for a call. Each file is read once, however many of its functions there are.
template <class Wanted>
void sites_from(const IndexSnapshot& snap, Row target, const std::vector<QueryEdge>& edges,
                Wanted&& wanted, std::vector<ReferenceSite>& out) {
    using Scopes = std::map<std::uint32_t, std::vector<const QueryEdge*>>;
    std::map<std::uint32_t, Scopes> files;
    for (const QueryEdge& e : edges) {
        const NodeRef& source = snap.graph().ref(e.node);
        const auto scope =
            source.row == kNoIndex ? analysis::extract::kNone : snap.row_def(source.row);
        files[source.file][scope].push_back(&e);
    }
    for (const auto& [file, scopes] : files) {
        if (snap.files()[file]->is_config()) {
            continue;
        }
        const auto& facts = snap.files()[file]->extracted->facts();
        for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
            const auto scope = scopes.find(facts.refs.enclosing[i]);
            const auto context = facts.refs.context[i];
            if (scope == scopes.end() || context == RefContext::import ||
                facts.refs.keyword_owner(i) != nullptr || !wanted(file, facts, i)) {
                continue;
            }
            // `cart.getSize()` reads a property, `user.name` calls a method.
            const bool calls =
                (context == RefContext::call || context == RefContext::instantiate) !=
                by_accessor(snap, facts, i, target);
            const QueryEdge* surest = nullptr;
            for (const QueryEdge* e : scope->second) {
                if (is_call(e->kind) == calls && (surest == nullptr || certain(*e))) {
                    surest = e;
                }
            }
            if (surest != nullptr) {
                const auto& range = facts.refs.range[i];
                ReferenceSite site{.file = file,
                                   .begin = range.bytes.begin,
                                   .end = range.bytes.end,
                                   .certain = certain(*surest),
                                   .source = surest->node,
                                   .line = range.start_line,
                                   .as = std::string(facts.str(facts.refs.name[i]))};
                out.push_back(std::move(site));
            }
        }
    }
}

/// By place, one for each: the surest.
void in_order(std::vector<ReferenceSite>& sites) {
    std::ranges::sort(
        sites, {}, [](const ReferenceSite& s) { return std::tuple(s.file, s.begin, !s.certain); });
    const auto again = std::ranges::unique(
        sites, {}, [](const ReferenceSite& s) { return std::pair(s.file, s.begin); });
    sites.erase(again.begin(), again.end());
}

} // namespace

Row member_of(const IndexSnapshot& snap, Row row) {
    const auto& t = snap.symbols();
    if (!runs(t.kind[row])) {
        return SymbolTable::kNoRow;
    }
    for (const auto twin : snap.graph().entity(snap.row_node(row))) {
        const Row parent = t.parent[snap.graph().ref(twin).row];
        if (parent != SymbolTable::kNoRow && is_type(t.kind[parent])) {
            return parent;
        }
    }
    const auto scope = scope_of(t.qualified_name(row), t.name(row));
    if (scope.empty()) {
        return SymbolTable::kNoRow;
    }
    const Row type = type_called(snap, scope, t.language(row), snap.row_file(row));
    return type != SymbolTable::kNoRow // `Box<T>::~Box` is of `Box`, unless a case has its own
               ? type
               : type_called(snap, template_part(scope), t.language(row), snap.row_file(row));
}

Row name_owner(const IndexSnapshot& snap, Row row) {
    const auto& t = snap.symbols();
    const auto name = t.name(row);
    const Row type = member_of(snap, row);
    if (type == SymbolTable::kNoRow) {
        return row;
    }
    const auto* language = snap.languages().find(t.language(row));
    const auto plain = name.substr(name.starts_with('~') ? 1 : 0);
    return language != nullptr && plain == t.name(type) && language->constructs(plain, plain) ? type
                                                                                              : row;
}

/// Type `node` declares a constructor: what makes one runs that, not an inherited one.
bool Constructors::declared_by(std::uint32_t node) {
    const NodeRef& ref = snap_.graph().ref(node);
    if (ref.row == kNoIndex) {
        return false;
    }
    const auto [types, fresh] = types_.try_emplace(ref.file);
    if (fresh) { // of the file once: a test's thirty subclasses are all in it
        for (const Row row : snap_.rows_of_file(ref.file)) {
            if (const Row type = constructed(snap_, row); type != SymbolTable::kNoRow) {
                types->second.insert(type);
            }
        }
    }
    return types->second.contains(ref.row);
}

std::vector<std::uint32_t> types_made_by(const IndexSnapshot& snap, std::uint32_t node) {
    Constructors constructors(snap);
    return types_made_by(snap, node, constructors);
}

std::vector<std::uint32_t> types_made_by(const IndexSnapshot& snap, std::uint32_t node,
                                         Constructors& constructors) {
    const auto& g = snap.graph();
    std::vector<std::uint32_t> types;
    if (const auto type = constructed_type(snap, node); type != kNoIndex) {
        types.push_back(type);
    }
    std::set<std::uint32_t> seen(types.begin(), types.end());
    for (std::size_t i = 0; i < types.size(); ++i) {
        const std::uint32_t type = types[i];
        for (const QueryEdge& e : g.in(type)) {
            if (e.kind == EdgeKind::extends && certain(e) && seen.insert(e.node).second &&
                !constructors.declared_by(e.node)) {
                types.push_back(e.node);
            }
        }
    }
    return types;
}

namespace {

/// The uses of `node`: `edges_to(n)` gives the edges to it, and to the types it makes.
template <class EdgesTo>
std::vector<QueryEdge> gathered(const IndexSnapshot& snap, std::uint32_t node,
                                Constructors& constructors, EdgesTo&& edges_to) {
    std::vector<QueryEdge> out = edges_to(node);
    const auto types = types_made_by(snap, node, constructors);
    if (types.empty()) {
        return out;
    }
    std::map<std::pair<std::uint32_t, EdgeKind>, std::size_t> at;
    for (std::size_t i = 0; i < out.size(); ++i) {
        at.emplace(std::pair{out[i].node, out[i].kind}, i);
    }
    for (const std::uint32_t type : types) {
        for (const QueryEdge& e : edges_to(type)) {
            if (!is_call(e.kind)) { // `Till(3)` is a call where no `new` is written
                continue;
            }
            const auto [entry, added] = at.try_emplace(std::pair{e.node, e.kind}, out.size());
            if (added) {
                out.push_back(e);
            } else if (!certain(out[entry->second]) && certain(e)) {
                out[entry->second] = e;
            }
        }
    }
    return out;
}

/// Adds to `out` the uses `edges` of a method that `node` overrides: which of the two each of
/// them runs, the value decides. But for its own `super.step()`, which never runs itself.
void add_through(const QueryGraph& g, std::uint32_t node, const std::vector<QueryEdge>& edges,
                 std::vector<QueryEdge>& out) {
    std::set<std::pair<std::uint32_t, EdgeKind>> has;
    for (const QueryEdge& e : out) {
        has.emplace(e.node, e.kind);
    }
    for (QueryEdge e : edges) {
        if (is_dependency(e.kind) && g.canonical(e.node) != g.canonical(node) &&
            has.emplace(e.node, e.kind).second) {
            e.provenance = analysis::graph::Provenance::heuristic;
            out.push_back(e);
        }
    }
}

} // namespace

std::vector<QueryEdge> uses_of(const IndexSnapshot& snap, std::uint32_t node) {
    Constructors constructors(snap);
    auto out = gathered(snap, node, constructors,
                        [&](std::uint32_t n) { return snap.graph().entity_in(n); });
    for (const auto base : overridden_by(snap, node)) {
        add_through(snap.graph(), node, snap.graph().entity_in(base), out);
    }
    return out;
}

std::vector<QueryEdge> UsesWalk::uses_of(std::uint32_t node, std::uint64_t walks) {
    const auto& g = snap_.graph();
    std::vector<std::uint32_t> sets;
    std::vector<std::uint32_t> made; // of the types it makes: only their calls use it
    auto out = gathered(snap_, node, constructors_,
                        [&](std::uint32_t n) { return g.entity_in(n, n == node ? sets : made); });
    std::ranges::copy_if(made, std::back_inserter(sets),
                         [&](std::uint32_t set) { return is_call(g.set_kind(set)); });
    put_back(sets, walks, out);
    for (const auto base : overridden_by(snap_, node)) {
        auto& given = through_[g.canonical(base)];
        if ((walks & ~given) != 0) {
            given |= walks;
            sets.clear();
            auto edges = g.entity_in(base, sets);
            put_back(sets, walks, edges);
            add_through(g, node, edges, out);
        }
    }
    return out;
}

void UsesWalk::put_back(const std::vector<std::uint32_t>& sets, std::uint64_t walks,
                        std::vector<QueryEdge>& out) {
    for (const auto set : sets) {
        if ((walks & ~given_[set]) != 0) {
            given_[set] |= walks;
            snap_.graph().put_back_in(set, out);
        }
    }
}

std::vector<ReferenceSite> construction_sites(const IndexSnapshot& snap, std::uint32_t node) {
    std::vector<ReferenceSite> out;
    const auto types = types_made_by(snap, node);
    // `super(1)`, `: base(1)`: the calls of a constructor itself, by no name.
    const auto runs = [](const FileFacts& facts, std::uint32_t ref) {
        return analysis::extract::runs_constructor(facts.str(facts.refs.receiver[ref]));
    };
    if (!types.empty()) {
        auto edges = snap.graph().entity_in(node);
        std::erase_if(edges, [](const QueryEdge& e) { return !is_call(e.kind); });
        sites_from(
            snap, snap.graph().ref(node).row, edges,
            [&](std::uint32_t, const FileFacts& facts, std::uint32_t ref) {
                return runs(facts, ref);
            },
            out);
    }
    for (const std::uint32_t type : types) {
        Aliases aliases(snap, snap.graph().ref(type).row);
        const auto name = snap.symbols().name(snap.graph().ref(type).row);
        auto edges = snap.graph().entity_in(type);
        std::erase_if(edges, [](const QueryEdge& e) { return !is_call(e.kind); });
        sites_from(
            snap, snap.graph().ref(type).row, edges,
            [&](std::uint32_t file, const FileFacts& facts, std::uint32_t ref) {
                return facts.str(facts.refs.name[ref]) == name || runs(facts, ref) ||
                       aliases.at(file, facts, ref);
            },
            out);
    }
    in_order(out);
    return out;
}

std::vector<Row> constructors_run(const IndexSnapshot& snap, std::uint32_t node) {
    const auto& g = snap.graph();
    std::set<std::uint32_t> seen; // broken source may extend itself
    while (seen.insert(node).second) {
        const NodeRef& type = g.ref(node);
        if (type.row == kNoIndex) {
            return {};
        }
        std::vector<Row> own;
        std::ranges::copy_if(snap.rows_of_file(type.file), std::back_inserter(own),
                             [&](Row row) { return constructed(snap, row) == type.row; });
        if (!own.empty()) {
            return own;
        }
        std::vector<QueryEdge> above;
        std::ranges::copy_if(g.out(node), std::back_inserter(above), [](const QueryEdge& e) {
            return e.kind == EdgeKind::extends || e.kind == EdgeKind::extends_candidate;
        });
        if (above.size() != 1 || !certain(above.front())) {
            return {};
        }
        node = above.front().node;
    }
    return {};
}

std::vector<ReferenceSite> alias_sites(const IndexSnapshot& snap, std::uint32_t node) {
    std::vector<ReferenceSite> out;
    const Row row = snap.graph().ref(node).row;
    if (row == kNoIndex) {
        return out;
    }
    Aliases aliases(snap, row);
    auto edges = snap.graph().entity_in(node);
    std::erase_if(edges, [](const QueryEdge& e) { return !is_dependency(e.kind); });
    sites_from(
        snap, row, edges,
        [&](std::uint32_t file, const FileFacts& facts, std::uint32_t ref) {
            return aliases.at(file, facts, ref) || by_accessor(snap, facts, ref, row);
        },
        out);
    in_order(out);
    return out;
}

} // namespace ulsp::indexer
