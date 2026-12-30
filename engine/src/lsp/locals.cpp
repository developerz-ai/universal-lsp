#include "lsp/locals.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <utility>

namespace ulsp::lsp::detail {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::Span;
using analysis::parse::LocalNames;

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

LocalsAt::LocalsAt(ViewPtr view, const FileFacts& facts, const std::stop_token& stop)
    : view_(std::move(view)), facts_(facts), names_(view_->names(stop)) {
    if (names_ == nullptr) {
        return;
    }
    named_.reserve(facts.defs.size());
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        named_.emplace_back(facts.defs.name_range[d].bytes.begin, d);
    }
    std::ranges::sort(named_);
    for (const auto& range : facts.imports.range) {
        imports_.push_back(range.bytes);
    }
    std::ranges::sort(imports_, {}, &Span::begin);
    for (std::size_t i = 1; i < imports_.size(); ++i) { // one may stand in another
        imports_[i].end = std::max(imports_[i].end, imports_[i - 1].end);
    }
}

const std::vector<LocalsAt::Taken>& LocalsAt::taken(std::string_view name) {
    const auto [known, fresh] = taken_.try_emplace(name);
    std::vector<Taken>& out = known->second;
    if (!fresh) {
        return out;
    }
    const auto scopes = names_->index().scopes();
    for (std::uint32_t d = 0; d < facts_.defs.size(); ++d) {
        if (facts_.defs.parent[d] == kNone || analysis::extract::is_member(facts_, d) ||
            facts_.str(facts_.defs.name[d]) != name) {
            continue;
        }
        const auto range = facts_.defs.range[d].bytes;
        auto scope = names_->index().scope_at(range.begin);
        while (scope != 0 && scopes[scope].begin >= range.begin && scopes[scope].end <= range.end) {
            scope = scopes[scope].parent;
        }
        // A class body that no scope in it sees (Python's) hides nothing from one.
        if (!scopes[scope].own) {
            out.push_back({scope, facts_.defs.name_range[d].bytes.begin});
        }
    }
    std::ranges::sort(out, {}, &Taken::scope);
    return out;
}

/// Whether a function or a class of the name, written in a function, stands
/// between the local and its use: `function f(run) { function run() {} run(); }`.
bool LocalsAt::hidden(const LocalNames::Variable& local, std::uint32_t offset) {
    const std::vector<Taken>& taken = this->taken(local.name);
    if (taken.empty()) {
        return false;
    }
    const auto scopes = names_->index().scopes();
    // From the inside out: parents stand before their children.
    for (auto scope = names_->index().scope_at(offset); scope >= local.scope;
         scope = scopes[scope].parent) {
        for (const Taken& each : std::ranges::equal_range(taken, scope, {}, &Taken::scope)) {
            if (each.position != local.position) {
                return true;
            }
        }
        if (scope == 0) {
            return false;
        }
    }
    return false;
}

std::optional<Local> LocalsAt::at(std::uint32_t offset) {
    const auto* use = names_ == nullptr ? nullptr : names_->at(offset);
    if (use == nullptr || use->variable == Names::kNoVariable) {
        return std::nullopt;
    }
    const auto& local = names_->variables()[use->variable];
    const auto import = std::ranges::upper_bound(imports_, local.position, {}, &Span::begin);
    if (import != imports_.begin() && local.position < std::prev(import)->end) {
        return std::nullopt; // the import knows where the name comes from
    }
    if (hidden(local, use->position)) {
        return std::nullopt;
    }
    const auto named = std::ranges::lower_bound(named_, std::pair(local.position, 0U));
    const auto def =
        named != named_.end() && named->first == local.position ? named->second : kNone;
    const bool shared = def != kNone && (local.file_scope || of_a_type(facts_, def));
    return Local{view_, names_, use->variable, {use->position, use->end()}, def, shared};
}

std::optional<Local> local_at(const ViewPtr& view, const FileFacts& facts, std::uint32_t offset,
                              const std::stop_token& stop) {
    return LocalsAt(view, facts, stop).at(offset);
}

} // namespace ulsp::lsp::detail
