#include "engine/index/queries.hpp"
#include "engine/index/symbol_parts.hpp"
#include "lsp/ends.hpp"
#include "lsp/imported.hpp"
#include "lsp/led_files.hpp"
#include "lsp/other_names.hpp"
#include "lsp/owners.hpp"
#include "lsp/unsaved_documents.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <utility>

namespace ulsp::lsp::detail {

using analysis::extract::RefContext;
using analysis::graph::EdgeKind;

namespace {

using analysis::graph::is_candidate;

/// What the indexed text of files says behind `extends`: there a buffer of the file is asked. An
/// `impl` that stands apart from its type, and what no word says, an edge alone knows.
class SaidBases {
public:
    explicit SaidBases(const indexer::IndexSnapshot& snap) : snap_(snap) {}

    /// Whether the definition of `row` said there that it is built on `base`: by a name that the
    /// imports of the file have for it, or by one that is none of what it is built on, as `Parent`
    /// of `import Parent from "./base"` is.
    bool of(Row row, Row base) {
        const auto file = snap_.row_file(row);
        const auto [known, fresh] = files_.try_emplace(file);
        auto& its = known->second;
        const FileFacts& facts = snap_.files()[file]->extracted->facts();
        for (std::uint32_t r = 0; fresh && r < facts.refs.size(); ++r) {
            if (facts.refs.context[r] == RefContext::inherit) {
                its[facts.refs.enclosing[r]].insert(facts.written(r));
            }
        }
        const auto said = its.find(snap_.row_def(row));
        if (said == its.end()) {
            return false;
        }
        auto others = said->second;
        const auto take = [&](Row type) {
            return std::ranges::count_if(
                       names_in(facts, snap_.symbols().name(type)),
                       [&](std::string_view name) { return others.erase(name) != 0; }) != 0;
        };
        if (take(base)) {
            return true;
        }
        for (const indexer::QueryEdge& e : snap_.graph().out(snap_.row_node(row))) {
            if (const Row type = snap_.graph().ref(e.node).row;
                type_edge(e.kind) && type != kNoRow) {
                (void)take(type);
            }
        }
        return !others.empty() && (script(facts.language) || facts.language == "python");
    }

private:
    const indexer::IndexSnapshot& snap_;
    /// By file, then by definition: the names behind its `extends`.
    std::map<std::uint32_t, std::map<std::uint32_t, std::set<std::string_view>>> files_;
};

/// What reference `ref` of a buffer, behind `extends`, says that the type around it is built on.
std::vector<Symbol> base_at(Asked& ask, std::uint32_t ref) {
    auto out = meant(ask, ref);
    std::erase_if(out, [](const Symbol& s) { return s.row == kNoRow && s.def == kNone; });
    if (out.empty()) { // the only type of the name, where a file sees it without an import
        Owners owners(ask.service, ask.view, ask.ctx, ask.stop);
        if (const auto base = owners.base(owners.here(), ref)) {
            out.push_back(owners.symbol(*base));
        }
    }
    return out;
}

/// Who the types of a buffer are built on: by each of them, all that it names.
std::map<std::uint32_t, std::vector<Symbol>> bases_in(Asked& ask,
                                                      const std::set<std::string_view>& names) {
    std::map<std::uint32_t, std::vector<Symbol>> out;
    const FileFacts& facts = ask.facts;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (facts.refs.context[r] == RefContext::inherit && facts.refs.enclosing[r] != kNone &&
            names.contains(facts.written(r))) {
            std::ranges::move(base_at(ask, r), std::back_inserter(out[facts.refs.enclosing[r]]));
        }
    }
    return out;
}

/// The types of the document of `ask` that say they are built on `symbol`. `file`: the index has it
/// so, though what it says of its bases is asked of the text (led_files.hpp).
void add_live(Asked& ask, const Symbol& symbol, std::optional<std::uint32_t> file, Ends& out) {
    std::set<std::string_view> said;
    for (std::uint32_t r = 0; r < ask.facts.refs.size(); ++r) {
        if (ask.facts.refs.context[r] == RefContext::inherit) {
            said.insert(ask.facts.written(r));
        }
    }
    for (const auto& [def, bases] : bases_in(ask, names_of(ask, symbol, said))) {
        const auto its = std::ranges::find_if(
            bases, [&](const Symbol& base) { return same_definition(base, symbol); });
        if (its == bases.end()) {
            continue;
        }
        const Row row = file ? indexed_row(*ask.ctx.snap, *file, *ask.view, def, ask.stop) : kNoRow;
        out.add(row != kNoRow ? symbol_for_row(ask.service, ask.ctx.folder, ask.ctx.snap, row,
                                               its->certain, ask.stop)
                              : ask.symbol(def, its->certain,
                                           std::string(ask.facts.str(ask.facts.defs.name[def]))));
    }
}

} // namespace

std::vector<Symbol> bases_of(Service& service, const Symbol& symbol, const std::stop_token& stop) {
    Ends out;
    bool changed = false; // what it says, since it was indexed
    const auto say = [&](Asked& ask, std::uint32_t def) {
        for (std::uint32_t r = 0; r < ask.facts.refs.size(); ++r) {
            if (ask.facts.refs.context[r] == RefContext::inherit &&
                ask.facts.refs.enclosing[r] == def) {
                for (Symbol& base : base_at(ask, r)) {
                    out.add(std::move(base));
                }
            }
        }
        changed = true;
    };
    if (symbol.view && symbol.def != kNone) {
        Asked ask =
            symbol.row == kNoRow
                ? Asked(service, symbol.view, stop)
                : asked_of(service, symbol, symbol.snap->row_file(symbol.row), symbol.view, stop);
        if (!ask.indexed) {
            say(ask, symbol.def);
        }
    }
    if (symbol.row == kNoRow) {
        return out.take();
    }
    const auto& snap = symbol.snap;
    const auto file = snap->row_file(symbol.row);
    std::vector<std::pair<Row, Symbol>> indexed;
    for (const indexer::QueryEdge& e : snap->graph().out(snap->row_node(symbol.row))) {
        const Row row = snap->graph().ref(e.node).row;
        if (type_edge(e.kind) && row != kNoRow) {
            indexed.emplace_back(row, symbol_for_row(service, symbol.folder, snap, row,
                                                     !is_candidate(e.kind), stop));
        }
    }
    // The text of its file is as it was, and an unsaved one may lead it elsewhere (led_files.hpp).
    if (!changed && std::ranges::any_of(indexed, [&](const auto& base) {
            return led_files(service, base.second, snap, stop).contains(file);
        })) {
        for (const Unsaved& anew : as_new(service, symbol.folder, snap, {file})) {
            Asked ask = asked_of(service, symbol.folder, snap, anew, stop);
            say(ask, live_def(*snap, symbol.row, *anew.view, stop));
        }
    }
    SaidBases said(*snap);
    for (auto& [row, base] : indexed) {
        if (!(changed && said.of(symbol.row, row))) {
            out.add(std::move(base));
        }
    }
    return out.take();
}

std::vector<Symbol> built_on(Service& service, const Symbol& symbol, const std::stop_token& stop) {
    Ends out;
    const auto in_document = [&](const indexer::SnapshotPtr& snap, const Unsaved& document,
                                 std::optional<std::uint32_t> file = {}) {
        Asked ask = asked_of(service, symbol.folder, snap, document, stop);
        add_live(ask, symbol, file, out);
    };
    // Those that an unsaved text leads to it, or away from it.
    const auto in_led = [&](const indexer::SnapshotPtr& snap, const std::set<std::uint32_t>& led) {
        for (const Unsaved& each : as_new(service, symbol.folder, snap, led)) {
            in_document(snap, each, snap->file_index(each.relative));
        }
    };
    if (symbol.row == kNoRow) { // no other file that is saved has heard of it
        const auto snap = symbol.folder ? symbol.folder->snapshot(stop) : nullptr;
        if (snap && symbol.view) {
            for (const auto& document : unsaved_documents(service, symbol.folder, *snap,
                                                          symbol.view->facts(stop).language)) {
                in_document(snap, document);
            }
            in_led(snap, led_files(service, symbol, snap, stop));
        } else if (symbol.view) {
            Asked ask(service, symbol.view, stop);
            add_live(ask, symbol, std::nullopt, out);
        }
        return out.take();
    }
    const indexer::IndexSnapshot& snap = *symbol.snap;
    const auto documents = unsaved_documents(service, symbol.folder, snap);
    const auto led = led_files(service, symbol, symbol.snap, stop);
    SaidBases said(snap);
    for (const indexer::QueryEdge& e : snap.graph().in(snap.row_node(symbol.row))) {
        const indexer::NodeRef& ref = snap.graph().ref(e.node);
        if (!type_edge(e.kind) || ref.row == kNoRow) {
            continue;
        }
        const bool changed = shown_otherwise(documents, ref.file);
        if ((changed || led.contains(ref.file)) && said.of(ref.row, symbol.row)) {
            continue; // the text says it, or no longer
        }
        Symbol type = symbol_for_row(service, symbol.folder, symbol.snap, ref.row,
                                     !is_candidate(e.kind), stop);
        if (!changed || type.def != kNone) {
            out.add(std::move(type));
        }
    }
    for (const auto& document :
         unsaved_documents(service, symbol.folder, snap, snap.symbols().language(symbol.row))) {
        in_document(symbol.snap, document);
    }
    in_led(symbol.snap, led);
    return out.take();
}

Asked asked_of(Service& service, const Symbol& symbol, std::uint32_t file, const ViewPtr& view,
               const std::stop_token& stop) {
    return {service, view,
            Context{symbol.folder, symbol.snap->files()[file]->path, symbol.snap, file}, stop};
}

std::vector<Symbol> meant(Asked& ask, std::uint32_t ref) {
    auto out = resolve(ask, ask.cursor(ref));
    const auto proven = std::ranges::find_if(out, &Symbol::certain);
    if (proven != out.end()) {
        return {std::move(*proven)};
    }
    std::erase_if(out, [](const Symbol& s) { return s.namesake; });
    return out;
}

Reaches reaches(Asked& ask, const Cursor& cursor, const Symbol& symbol) {
    auto proven = resolve(ask, cursor);
    std::erase_if(proven, [](const Symbol& each) {
        // Nobody means what its file has no more: it was moved, or deleted.
        const bool gone = each.row != kNoRow && each.view && each.def == kNone;
        return !each.certain || gone;
    });
    const auto its = std::ranges::count_if(
        proven, [&](const Symbol& each) { return same_definition(each, symbol); });
    if (its == 0) {
        return proven.empty() ? Reaches::nothing : Reaches::another;
    }
    // `function pick(a: string); function pick(a: any) {}`: one function.
    const Symbol& first = proven.front();
    const auto& defs = ask.facts.defs;
    const auto of_type = [&](const Symbol& each) { // `static pick()` is another
        return (defs.modifiers[each.def] & analysis::extract::modifier::static_) != 0;
    };
    const bool one = indexer::one_meaning(ask.facts.language) &&
                     std::ranges::all_of(proven, [&](const Symbol& each) {
                         return each.view == ask.view && first.view == ask.view &&
                                each.def != kNone && first.def != kNone &&
                                defs.parent[each.def] == defs.parent[first.def] &&
                                of_type(each) == of_type(first);
                     });
    return one || std::cmp_equal(its, proven.size()) ? Reaches::it : Reaches::among;
}

bool may_be_called(const Symbol& symbol) {
    const auto kind = symbol.view->facts({}).defs.kind[symbol.def];
    return analysis::extract::callable(kind) || analysis::extract::names_type(kind);
}

EndKey key_of(const Symbol& symbol) {
    if (symbol.module != kNone) {
        return {.in = identity(*symbol.snap), .module = symbol.module};
    }
    if (symbol.row != kNoRow) {
        const auto& snap = *symbol.snap;
        return {.in = identity(snap), .node = snap.graph().canonical(snap.row_node(symbol.row))};
    }
    return {.in = symbol.view.get(), .def = symbol.def};
}

} // namespace ulsp::lsp::detail
