#include "index/program_starts.hpp"

#include "analysis/index/beside_code.hpp"

#include <algorithm>
#include <tuple>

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

/// A decorator, an annotation or an attribute that may hand a definition to somebody:
/// `@app.command()`.
ProgramStarts::Decorators ProgramStarts::decorators_in(const FileFacts& facts,
                                                       Entrypoints& entrypoints) {
    const auto& refs = facts.refs;
    const auto& defs = facts.defs;
    Decorators out{std::vector<bool>(defs.size(), false),
                   std::vector<std::uint32_t>(defs.size(), kNoIndex)};
    // The definitions of each scope, by where the name stands: a file of a thousand has as many
    // references to look through.
    std::vector<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>> inside;
    inside.reserve(defs.size());
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        inside.emplace_back(defs.parent[d], defs.name_range[d].bytes.begin, d);
    }
    std::ranges::sort(inside);
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (refs.context[r] != RefContext::decorate ||
            entrypoints.private_decorator(facts.language, facts.str(refs.name[r]))) {
            continue;
        }
        const auto at = refs.range[r].bytes.begin;
        const auto around = refs.enclosing[r];
        if (around != kNone && at < defs.name_range[around].bytes.begin) {
            out.on[around] = true; // Java's stands in the declaration, Python's in front of it
            continue;
        }
        const auto next = std::ranges::lower_bound(inside, std::tuple{around, at, 0U});
        if (next != inside.end() && std::get<0>(*next) == around) {
            const auto def = std::get<2>(*next);
            out.on[def] = true;
            out.first[def] = std::min(out.first[def], at);
        }
    }
    for (std::uint32_t d = 0; d < defs.size(); ++d) { // who has a class has its methods
        out.on[d] = out.on[d] || (defs.parent[d] != kNone && out.on[defs.parent[d]]);
    }
    return out;
}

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

bool ProgramStarts::is_program(std::uint32_t file) {
    const auto& record = *snap_.files()[file];
    return std::ranges::any_of(snap_.rows_of_file(file), [&](Row row) { return at(row); }) ||
           (!record.is_config() && entrypoints_.file_below(record.language(), record.path));
}

bool ProgramStarts::loaded(std::uint32_t file) const {
    const auto& g = snap_.graph();
    return std::ranges::any_of(g.in(snap_.file_node(file)), [&](const QueryEdge& e) {
        return e.kind == analysis::graph::EdgeKind::imports && g.ref(e.node).file != file;
    });
}

const ProgramStarts::Decorators& ProgramStarts::decorators(std::uint32_t file) {
    const auto [at, fresh] = decorators_.try_emplace(file);
    if (fresh) {
        at->second = decorators_in(*snap_.files()[file]->extracted->full(), entrypoints_);
    }
    return at->second;
}

bool ProgramStarts::decorated(Row row) {
    return decorators(snap_.row_file(row)).on[snap_.row_def(row)];
}

bool ProgramStarts::in_a_decorator(Row row, std::uint32_t at) {
    const auto file = snap_.row_file(row);
    const auto def = snap_.row_def(row);
    const auto first = decorators(file).first[def];
    const auto& names = snap_.files()[file]->extracted->surface().defs.name_range;
    return first != kNoIndex && first <= at && at < names[def].bytes.begin;
}

bool ProgramStarts::found_by_place(Row row) {
    return entrypoints_.file_below(snap_.symbols().language(row),
                                   snap_.files()[snap_.row_file(row)]->path);
}

} // namespace ulsp::indexer
