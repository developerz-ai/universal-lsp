#include "lsp/patterns.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "engine/index/callers.hpp"
#include "lsp/imported.hpp"
#include "lsp/members.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::parse::FieldPath;
using analysis::parse::LocalNames;

/// Whether `symbol` is a member of a type: what a key of a pattern can mean.
bool names_a_member(const Symbol& symbol, const std::stop_token& stop) {
    if (symbol.view) {
        return symbol.def != kNone && of_a_type(symbol.view->facts(stop), symbol.def);
    }
    if (!symbol.snap || symbol.row == kNoRow) {
        return false;
    }
    const auto& record = symbol.snap->files()[symbol.snap->row_file(symbol.row)];
    return !record->is_config() &&
           of_a_type(record->extracted->facts(), symbol.snap->row_def(symbol.row));
}

/// What `if let total {` unwraps: the `total` of the scope around it.
std::vector<Symbol> unwrapped(Service& service, const ViewPtr& view, const Cursor& cursor,
                              const LocalNames::Variable& variable, const LocalNames& names,
                              const std::stop_token& stop) {
    if (variable.outer != LocalNames::kNoVariable) {
        const auto outer =
            cursor_at(*view, view->facts(stop), names.variables()[variable.outer].position);
        return outer ? resolve(service, view, *outer, stop) : std::vector<Symbol>{};
    }
    auto out = resolve_past_locals(service, view, cursor, stop);
    std::erase_if(out, [](const Symbol& s) { return !s.certain; });
    return out;
}

/// `new Till(3)` says the class, and runs what makes one: its constructor, behind it.
void add_constructors(Service& service, const ViewPtr& view, const Cursor& cursor,
                      std::vector<Symbol>& found, const std::stop_token& stop) {
    const FileFacts& facts = view->facts(stop);
    if (!script(facts.language) || cursor.kind != Cursor::Kind::reference ||
        facts.refs.context[cursor.index] != analysis::extract::RefContext::instantiate) {
        return;
    }
    for (std::size_t i = 0, types = found.size(); i < types; ++i) {
        const Symbol type = found[i];
        if (!type.certain || !type.snap || type.row == kNoRow) {
            continue;
        }
        for (const Row row : indexer::constructors_run(*type.snap, type.snap->row_node(type.row))) {
            found.push_back(symbol_for_row(service, type.folder, type.snap, row, true, stop));
        }
    }
}

} // namespace

bool out_of_sight(const Symbol& symbol, const DocView& view, const Cursor& cursor,
                  const std::stop_token& stop) {
    const bool bare = cursor.kind == Cursor::Kind::reference &&
                      view.facts(stop).refs.receiver[cursor.index].length == 0;
    return bare && symbol.view && symbol.def != kNone && symbol.view->uri() == view.uri() &&
           !analysis::extract::seen_at(symbol.view->facts(stop), symbol.def, cursor.begin);
}

std::vector<Symbol> entries(Service& service, const ViewPtr& view, const LocalNames::Member& member,
                            const std::stop_token& stop) {
    std::vector<Symbol> out;
    const FileFacts& facts = view->facts(stop);
    const Context ctx = context_of(service, *view, stop);
    if (ctx.snap) {
        const auto& table = ctx.snap->symbols();
        for_same_name_rows(*ctx.snap, member.of, facts.language, [&](Row type) {
            for (const Row row : ctx.snap->rows_of_file(ctx.snap->row_file(type))) {
                if (table.parent[row] == type && table.name(row) == member.name) {
                    out.push_back(symbol_for_row(service, ctx.folder, ctx.snap, row, true, stop));
                }
            }
            return out.size() < kMaxGuesses;
        });
    }
    for (std::uint32_t d = 0; out.empty() && d < facts.defs.size(); ++d) {
        const auto type = facts.defs.parent[d];
        if (type != kNone && facts.str(facts.defs.name[d]) == member.name &&
            facts.str(facts.defs.name[type]) == member.of) {
            out.push_back({ctx.folder, nullptr, kNoRow, view, d, true, std::string(member.name)});
        }
    }
    if (out.size() > 1) {
        std::ranges::for_each(out, [](Symbol& s) { s.certain = false; });
    }
    return out;
}

std::vector<Symbol> goes_to(Service& service, const ViewPtr& view, const Cursor& cursor,
                            const std::stop_token& stop) {
    const auto* names = view->names(stop);
    if (names == nullptr) {
        return resolve(service, view, cursor, stop);
    }
    const auto local = local_at(view, view->facts(stop), cursor.begin, stop);
    const auto field = names->fields().at(cursor.begin);
    std::vector<Symbol> read;
    if (field && field->from != FieldPath::From::nothing) {
        if (auto member = field_meant(service, view, *field, stop)) {
            read.push_back(std::move(*member));
        }
    } else if (field && cursor.kind == Cursor::Kind::reference) {
        read = resolve_past_locals(service, view, cursor, stop);
        std::erase_if(read,
                      [&](const Symbol& s) { return !s.certain || !names_a_member(s, stop); });
    } else if (local && local->declaration().begin == cursor.begin && local->meant().from_outer) {
        read = unwrapped(service, view, cursor, local->meant(), *names, stop);
    }
    if (!read.empty()) {
        return read;
    }
    auto out = resolve(service, view, cursor, stop);
    if (in_import(view->facts(stop), cursor) ||
        (!local && cursor.kind != Cursor::Kind::definition &&
         std::ranges::none_of(out, [](const Symbol& s) { return s.certain; }))) {
        // The file of `import * as till`, which resolve() leaves out.
        if (auto taken = imported(service, context_of(service, *view, stop), *view, cursor, stop)) {
            out = std::move(*taken);
        }
    }
    add_constructors(service, view, cursor, out, stop);
    // A key alone, `path` of `{ path: where }`, is no variable, whatever has its name.
    if (field && !local && cursor.kind != Cursor::Kind::reference) {
        std::erase_if(out, [&](const Symbol& s) { return !names_a_member(s, stop); });
    }
    return out;
}

} // namespace ulsp::lsp::detail
