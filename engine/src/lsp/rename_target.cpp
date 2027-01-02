#include "lsp/rename_target.hpp"

#include "analysis/extract/code_words.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/fixed_names.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/symbol_parts.hpp"
#include "index/contracts.hpp"
#include "lsp/asked.hpp"
#include "lsp/members.hpp"
#include "lsp/rename_local.hpp"
#include "lsp/rename_refusals.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

/// A constructor or a destructor that is called what its type is stands for the type.
void name_types(Service& service, std::vector<Symbol>& symbols, Cursor& cursor,
                const std::stop_token& stop) {
    std::vector<Symbol> out;
    for (Symbol& symbol : symbols) {
        const bool indexed = symbol.snap && symbol.row != kNoRow && !symbol.local;
        const Row owner = indexed ? indexer::name_owner(*symbol.snap, symbol.row) : symbol.row;
        if (owner != symbol.row) {
            symbol =
                symbol_for_row(service, symbol.folder, symbol.snap, owner, symbol.certain, stop);
            if (cursor.name.ends_with(symbol.name)) { // `~Gate`
                cursor.begin = cursor.end - static_cast<std::uint32_t>(symbol.name.size());
                cursor.name = symbol.name;
            }
        }
        if (!indexed || std::ranges::find(out, owner, &Symbol::row) == out.end()) {
            out.push_back(std::move(symbol));
        }
    }
    symbols = std::move(out);
}

/// Where to rename instead of at `cursor` of `here`: at one of `symbols`, each with its place, for
/// who asks at a declaration takes that for the definition.
std::string at_the_definition(Service& service, const std::vector<Symbol>& symbols,
                              const Cursor& cursor, const DocView& here) {
    constexpr std::size_t named = 3;
    std::string places;
    std::size_t count = 0;
    for (const Symbol& each : symbols) {
        if (!each.snap || each.row == kNoRow) {
            continue;
        }
        const auto& snap = *each.snap;
        const auto its = indexer::view(snap, snap.row_node(each.row));
        const auto& defs = snap.files()[snap.row_file(each.row)]->extracted->surface().defs;
        const bool asked = defs.name_range[snap.row_def(each.row)].bytes.begin == cursor.begin &&
                           service.uri_for(*each.folder, its.path) == here.uri();
        if (!asked && ++count <= named) {
            places += (count == 1 ? "" : ", ") + its.path + ":" + std::to_string(its.line);
        }
    }
    return count == 0
               ? "use the MCP rename tool, whose allow_heuristic and keep say what to rename"
               : "rename at the definition itself, " + places + (count > named ? ", ..." : "");
}

/// Leaves the first of `symbols` where the others are proven to be its other definitions, as the
/// clauses of an Elixir function are: they are renamed with it, whichever of them the place means.
/// Whether it can mean something else, what is asked of all their uses says (refuse_unproven).
void join_parts(Service& service, std::vector<Symbol>& symbols, const std::stop_token& stop) {
    if (symbols.size() < 2 || std::ranges::any_of(symbols, [&](const Symbol& each) {
            return each.snap == nullptr || each.snap != symbols.front().snap ||
                   each.row == kNoRow || each.local || each.namesake;
        })) {
        return;
    }
    const Symbol& first = symbols.front();
    const auto parts =
        indexer::other_parts(*first.snap, first.row, name_scan(service, first, 0, stop));
    const auto joined = [&](const Symbol& each) {
        return each.row == first.row ||
               std::ranges::any_of(parts, [&](const indexer::SymbolPart& part) {
                   return part.proven && part.row == each.row;
               });
    };
    if (std::ranges::all_of(symbols, joined)) {
        symbols.erase(symbols.begin() + 1, symbols.end());
        symbols.front().certain = true;
    }
}

bool is_route(const Symbol& symbol, const std::stop_token& stop) {
    if (symbol.snap && symbol.row != kNoRow) {
        return symbol.snap->symbols().kind[symbol.row] == analysis::graph::NodeKind::route;
    }
    return symbol.view && symbol.def != kNone &&
           symbol.view->facts(stop).defs.kind[symbol.def] == analysis::extract::DefKind::route;
}

/// Whether the language gives the name of `symbol` its meaning, a definition that only its document
/// has (indexer::fixed_name asks the index): a constructor's, an operator's, Go's `init` and what
/// its library calls on any value, `String`.
bool is_fixed(const Symbol& symbol, const std::stop_token& stop) {
    const auto& facts = symbol.view->facts(stop);
    const auto& defs = facts.defs;
    const auto modifiers = defs.modifiers[symbol.def];
    const auto& language = *symbol.view->language();
    const auto& constructors = language.constructors();
    const auto type = defs.parent[symbol.def];
    return (modifiers & analysis::extract::modifier::implicit) != 0 ||
           !indexer::contract_of(language, facts, symbol.def, symbol.name).empty() ||
           (defs.kind[symbol.def] == analysis::extract::DefKind::method &&
            (modifiers & analysis::extract::modifier::static_) == 0 &&
            (type == kNone || !analysis::extract::names_type(defs.kind[type]) ||
             indexer::has_constructors(facts.language, defs.kind[type])) &&
            std::ranges::find(constructors, symbol.name) != constructors.end());
}

/// Whether the word at `cursor` stands in a comment, or in a string that says more than it: a
/// rename writes neither, and would change what is called so somewhere else.
bool in_prose(const DocView& view, const FileFacts& facts, const Cursor& cursor) {
    const auto tree = view.tree();
    const auto* names = view.names({});
    if (cursor.kind != Cursor::Kind::word || !tree || analysis::extract::is_page(facts.language) ||
        (names != nullptr &&
         (names->member_at(cursor.begin) != nullptr || names->at(cursor.begin) != nullptr)) ||
        analysis::extract::names_it(view.text(), cursor.begin, cursor.end - cursor.begin)) {
        return false;
    }
    const TSNode root = ts_tree_root_node(tree.get());
    return analysis::extract::is_prose(
        ts_node_descendant_for_byte_range(root, cursor.begin, cursor.end),
        analysis::extract::quotes_lost_at(root, view.text()));
}

} // namespace

RenameTarget rename_target(Service& service, const rpc::RequestContext& context,
                           const ViewPtr& view) {
    const std::uint32_t offset = request_offset(context, *view, service.encoding());
    auto cursor = cursor_at(*view, view->facts(context.stop()), offset);
    if (!cursor) {
        refuse("there is no identifier at the cursor", "place the cursor on a symbol's name");
    }
    // `@fresh` is no identifier, and a bare word in its place is a local variable.
    if (cursor->name.starts_with('@') && view->facts(context.stop()).language == "ruby") {
        refuse("rename of `" + cursor->name +
                   "` refused: `attr_reader` and its like read an "
                   "instance variable by another name; nothing was changed",
               "edit the places that `references` lists, and the `attr_` lines of its class");
    }
    if (in_prose(*view, view->facts(context.stop()), *cursor)) {
        refuse("rename of `" + cursor->name +
                   "` refused: it stands in a comment or a string here, which no rename writes; "
                   "nothing was changed",
               "rename at the definition, or where it is used");
    }
    Asked ask(service, view, context.stop());
    std::vector<Symbol> symbols = resolve(ask, *cursor);
    if (!ask.indexed && std::ranges::none_of(symbols, &Symbol::certain)) {
        // The index has not looked at this text: the type that it gives the value says it.
        if (auto member = member_meant(ask, *cursor)) {
            symbols = {std::move(member->symbol)};
        }
    }
    name_types(service, symbols, *cursor, context.stop());
    join_parts(service, symbols, context.stop());
    if (symbols.empty()) {
        refuse("`" + cursor->name + "` resolves to no definition",
               "rename at a definition, or wait for the index (ulsp/settle)");
    }
    Symbol& first = symbols.front();
    const FileFacts& facts = view->facts(context.stop());
    if (first.name != cursor->name &&
        std::ranges::any_of(facts.imports.bound_names,
                            [&](const auto& bound) { return facts.str(bound) == cursor->name; })) {
        refuse("`" + cursor->name + "` is what an import calls `" + first.name +
                   "` in this file; nothing was changed",
               "edit the import and the uses here by hand, or rename `" + first.name + "` itself");
    }
    if (!first.certain) {
        refuse("rename of `" + cursor->name + "` refused: it reaches " +
                   std::to_string(symbols.size()) +
                   " definition(s) only through candidate edges the index did not prove; "
                   "nothing was changed",
               at_the_definition(service, symbols, *cursor, *view));
    }
    if (symbols.size() > 1 && symbols[1].certain) {
        refuse("rename of `" + cursor->name + "` refused: it means " +
                   std::to_string(symbols.size()) + " definitions; nothing was changed",
               at_the_definition(service, symbols, *cursor, *view));
    }
    const bool defined = !first.local || first.local->shared; // which a method of Python is too
    if (first.row == kNoRow && defined && first.view && first.def != kNone &&
        is_fixed(first, context.stop())) {
        refuse("`" + first.name + "` is a name of the language, which runs the definition by it",
               "write a function of the new name beside it, and edit the uses you know");
    }
    if (is_route(first, context.stop())) {
        refuse("`" + first.name +
                   "` is a route, and its name the path that a request is sent to, "
                   "which no code uses",
               "edit the path where the route stands, and in what sends the requests");
    }
    if (first.snap && first.row != kNoRow) {
        const auto& file = *first.snap->files()[first.snap->row_file(first.row)];
        if (std::ranges::binary_search(analysis::extract::titled_tests(file.extracted->surface()),
                                       first.snap->row_def(first.row))) {
            refuse("`" + first.name +
                       "` is a test, and its name the title it is written with, "
                       "which no code uses",
                   "edit the title where the test stands");
        }
        if (const auto fixed = indexer::fixed_name(*first.snap, first.row)) {
            refuse("`" + first.name + "` " + fixed->why,
                   fixed->type == kNoRow
                       ? "write a function of the new name beside it, and edit the uses you know"
                       : "rename the type itself, where its name stands");
        }
    }
    if (first.local && !first.local->shared) {
        check_local_rename(service, first, context.stop());
        return {*cursor, std::move(first), ask.ctx.snap};
    }
    if (first.param != kNone) {
        refuse("`" + cursor->name + "` names a parameter of what is called here",
               "rename it at the parameter");
    }
    if (!first.snap && first.def != kNone &&
        (first.folder == nullptr || first.folder->snapshot(context.stop()) == nullptr)) {
        refuse("`" + cursor->name + "` is not in the workspace index, so its uses are unknown",
               "save the file inside a workspace folder and retry after ulsp/settle");
    }
    return {*cursor, std::move(first), ask.ctx.snap};
}

} // namespace ulsp::lsp::detail
