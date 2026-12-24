#include "index/program_starts.hpp"

#include "analysis/index/beside_code.hpp"

#include <algorithm>

namespace ulsp::indexer {
namespace {

using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::RefContext;
using analysis::graph::NodeKind;

/// Whether loading the file runs a call: a script, a file of routes, a factory.
bool calls_at_its_top(const FileFacts& facts) {
    for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
        const auto context = facts.refs.context[i];
        const bool runs = context == RefContext::call || context == RefContext::instantiate;
        const auto at = facts.refs.range[i].bytes.begin;
        if (runs && facts.refs.enclosing[i] == kNone &&
            std::ranges::none_of(facts.imports.range, [&](const auto& import) {
                return import.bytes.begin <= at && at < import.bytes.end; // `require("x")`
            })) {
            return true;
        }
    }
    return false;
}

} // namespace

bool ProgramStarts::at(Row row) {
    const auto& t = snap_.symbols();
    const NodeKind kind = t.kind[row];
    return kind == NodeKind::route ||
           (analysis::graph::callable(kind) && !analysis::index::beside_code(t, row) &&
            entrypoints_.function(t.language(row), t.name(row)));
}

bool ProgramStarts::at_file(std::uint32_t file) {
    const auto& record = *snap_.files()[file];
    if (record.is_config() || analysis::index::is_document(record.language())) {
        return false;
    }
    // Loaded with the program too, and what the file runs at its top with it.
    return std::ranges::any_of(snap_.rows_of_file(file), [&](Row row) { return at(row); }) ||
           (!loaded(file) && calls_at_its_top(*record.extracted->full()));
}

bool ProgramStarts::loaded(std::uint32_t file) const {
    const auto& g = snap_.graph();
    return std::ranges::any_of(g.in(snap_.file_node(file)), [&](const QueryEdge& e) {
        return e.kind == analysis::graph::EdgeKind::imports && g.ref(e.node).file != file;
    });
}

bool ProgramStarts::decorated(Row row) const {
    const auto facts = snap_.files()[snap_.row_file(row)]->extracted->full();
    const auto& refs = facts->refs;
    const auto def = snap_.row_def(row);
    for (std::uint32_t i = 0; i < refs.size(); ++i) {
        if (refs.context[i] != RefContext::decorate) {
            continue;
        }
        // In the definition, or, as in Python, before it: the next one there is.
        const auto next = std::ranges::find_if(facts->defs.range, [&](const auto& range) {
            return range.bytes.begin >= refs.range[i].bytes.end;
        });
        if (refs.enclosing[i] == def || next - facts->defs.range.begin() == def) {
            return true;
        }
    }
    return false;
}

bool ProgramStarts::found_by_place(Row row) {
    return entrypoints_.file_below(snap_.symbols().language(row),
                                   snap_.files()[snap_.row_file(row)]->path);
}

} // namespace ulsp::indexer
