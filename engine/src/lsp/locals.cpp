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

DeclaredNames::DeclaredNames(const FileFacts& facts, const LocalNames* names) : names_(names) {
    const auto& defs = facts.defs;
    at_.reserve(defs.size());
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        at_.emplace_back(defs.name_range[d].bytes.begin, d);
        called_[facts.str(defs.name[d])].push_back(d);
    }
    std::ranges::sort(at_);
    for (const auto& range : facts.imports.range) {
        imports_.push_back(range.bytes);
    }
    std::ranges::sort(imports_, {}, &Span::begin);
    for (std::size_t i = 1; i < imports_.size(); ++i) { // one may stand in another
        imports_[i].end = std::max(imports_[i].end, imports_[i - 1].end);
    }
    if (names == nullptr) {
        return;
    }
    const auto scopes = names->index().scopes();
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (defs.parent[d] == kNone || analysis::extract::is_member(facts, d)) {
            continue;
        }
        const auto range = defs.range[d].bytes;
        auto scope = names->index().scope_at(range.begin);
        while (scope != 0 && scopes[scope].begin >= range.begin && scopes[scope].end <= range.end) {
            scope = scopes[scope].parent;
        }
        // A class body that no scope in it sees (Python's) hides nothing from one.
        if (!scopes[scope].own) {
            taken_[{facts.str(defs.name[d]), scope}].push_back(defs.name_range[d].bytes.begin);
        }
    }
}

std::span<const DeclaredNames::Placed> DeclaredNames::at(std::uint32_t position) const {
    return std::ranges::equal_range(at_, position, {}, &Placed::first);
}

std::span<const std::uint32_t> DeclaredNames::called(std::string_view name) const {
    const auto known = called_.find(name);
    return known == called_.end() ? std::span<const std::uint32_t>{} : known->second;
}

bool DeclaredNames::imports(std::uint32_t position) const {
    const auto after = std::ranges::upper_bound(imports_, position, {}, &Span::begin);
    return after != imports_.begin() && position < std::prev(after)->end;
}

bool DeclaredNames::hide(const LocalNames::Variable& local, std::uint32_t offset) const {
    const auto scopes = names_->index().scopes();
    // From the inside out: parents stand before their children.
    for (auto scope = names_->index().scope_at(offset); scope >= local.scope;
         scope = scopes[scope].parent) {
        const auto taken = taken_.find({local.name, scope});
        if (taken != taken_.end() && std::ranges::any_of(taken->second, [&](std::uint32_t at) {
                return at != local.position;
            })) {
            return true;
        }
        if (scope == 0) {
            break;
        }
    }
    return false;
}

std::optional<Local> local_at(const ViewPtr& view, const FileFacts& facts, std::uint32_t offset,
                              const std::stop_token& stop) {
    const auto* names = view->names(stop);
    const auto* use = names == nullptr ? nullptr : names->at(offset);
    if (use == nullptr || use->variable == LocalNames::kNoVariable) {
        return std::nullopt;
    }
    const auto& local = names->variables()[use->variable];
    const DeclaredNames& declared = view->declared(stop);
    if (declared.imports(local.position) || declared.hide(local, use->position)) {
        return std::nullopt; // of an import the index knows where the name comes from
    }
    const bool of_a_body = names->index().scopes()[local.scope].own;
    if (of_a_body && !declared.at(use->position).empty() &&
        names->index().scope_at(use->position) != local.scope) {
        return std::nullopt;
    }
    const auto defs = declared.at(local.position);
    const auto def = defs.empty() ? kNone : defs.front().second;
    const bool of_type = def != kNone && (of_a_body || of_a_type(facts, def));
    const bool shared = of_type || (def != kNone && local.file_scope);
    return Local{view, names, use->variable, {use->position, use->end()}, def, shared, of_type};
}

} // namespace ulsp::lsp::detail
