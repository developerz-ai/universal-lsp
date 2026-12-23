#include "lsp/locals.hpp"

#include <algorithm>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::parse::LocalNames;

/// The definition whose name is at `position`, or kNone.
std::uint32_t named_at(const FileFacts& facts, std::uint32_t position) {
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.defs.name_range[d].bytes.begin == position) {
            return d;
        }
    }
    return kNone;
}

/// Whether a function or a class of the name, written in a function, stands
/// between the local and its use: `function f(run) { function run() {} run(); }`.
bool hidden(const FileFacts& facts, const LocalNames& names, const LocalNames::Variable& local,
            std::uint32_t at) {
    const auto scopes = names.index().scopes();
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.defs.parent[d] == kNone || analysis::extract::is_member(facts, d) ||
            facts.str(facts.defs.name[d]) != local.name ||
            facts.defs.name_range[d].bytes.begin == local.position) {
            continue;
        }
        const auto range = facts.defs.range[d].bytes;
        auto scope = names.index().scope_at(range.begin);
        while (scope != 0 && scopes[scope].begin >= range.begin && scopes[scope].end <= range.end) {
            scope = scopes[scope].parent;
        }
        // A class body that no scope in it sees (Python's) hides nothing from one.
        const bool sees = !scopes[scope].own && scopes[scope].begin <= at && at < scopes[scope].end;
        if (sees && scope >= local.scope) { // parents before children
            return true;
        }
    }
    return false;
}

} // namespace

bool of_a_type(const FileFacts& facts, std::uint32_t def) {
    return analysis::extract::is_member(facts, def) || facts.defs.kind[def] == DefKind::enum_member;
}

std::vector<const LocalNames::Use*> Local::uses() const {
    std::vector<const LocalNames::Use*> out;
    for (const auto& use : names->uses()) {
        if (use.variable == variable) {
            out.push_back(&use);
        }
    }
    return out;
}

std::optional<Local> local_at(const ViewPtr& view, const FileFacts& facts, std::uint32_t offset,
                              const std::stop_token& stop) {
    const auto* names = view->names(stop);
    const auto* use = names == nullptr ? nullptr : names->at(offset);
    if (use == nullptr || use->variable == LocalNames::kNoVariable) {
        return std::nullopt;
    }
    const auto& local = names->variables()[use->variable];
    if (std::ranges::any_of(facts.imports.range, [&](const analysis::extract::Range& range) {
            return range.bytes.begin <= local.position && local.position < range.bytes.end;
        })) {
        return std::nullopt; // the import knows where the name comes from
    }
    const auto def = named_at(facts, local.position);
    if (hidden(facts, *names, local, use->position)) {
        return std::nullopt;
    }
    const bool shared = def != kNone && (local.file_scope || of_a_type(facts, def));
    return Local{view, names, use->variable, {use->position, use->end()}, def, shared};
}

} // namespace ulsp::lsp::detail
