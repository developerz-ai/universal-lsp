#include "analysis/parse/local_names.hpp"

#include "local_captures.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <utility>

namespace ulsp::analysis::parse {
namespace {

using Variable = LocalNames::Variable;

std::uint32_t variable_at(const std::vector<Variable>& variables, std::uint32_t position) {
    const auto found = std::ranges::lower_bound(variables, position, {}, &Variable::position);
    return found == variables.end() || found->position != position
               ? LocalNames::kNoVariable
               : static_cast<std::uint32_t>(found - variables.begin());
}

/// The entry of `entries` (by position) that `offset` is in or right behind, or null.
template <class T>
const T* around(const std::vector<T>& entries, std::uint32_t offset) {
    const auto next = std::ranges::upper_bound(entries, offset, {}, &T::position);
    return next != entries.begin() && offset <= std::prev(next)->end() ? &*std::prev(next)
                                                                       : nullptr;
}

/// Which type parameter a name means: scopes of their own, for a value may have the name too.
LocalsIndex types_of(LocalCaptures& captures) {
    LocalCaptures types;
    types.scopes = std::move(captures.type_scopes);
    types.definitions = std::move(captures.type_names);
    return LocalsIndex(types);
}

} // namespace

LocalNames LocalNames::build(const CompiledQuery& names_query, TSNode root, std::string_view source,
                             const RunOptions& options, RunResult& result) {
    auto captures =
        collect_locals(names_query, root, source, options, LocalUses::collected, result);
    return LocalNames(captures);
}

LocalNames::LocalNames(LocalCaptures& captures)
    : index_(captures), fields_(std::move(captures.fields)) {
    const auto definitions = index_.definitions();
    const auto sites = index_.declarations();
    const LocalsIndex types = types_of(captures);
    const auto parameters = types.definitions();
    const auto declared = types.declarations();
    for (std::size_t i = 0; i < definitions.size(); ++i) {
        if (!definitions[i].member_of.empty()) {
            members_.push_back(
                {definitions[i].name, definitions[i].position, definitions[i].member_of});
        } else if (sites[i].position == definitions[i].position) {
            variables_.push_back({.name = definitions[i].name,
                                  .position = definitions[i].position,
                                  .scope = definitions[i].scope,
                                  .file_scope = sites[i].file_scope});
        }
    }
    for (std::size_t i = 0; i < parameters.size(); ++i) {
        // Outside of every declaration it stands in broken source: whose it is, nobody can say.
        if (declared[i].position == parameters[i].position && !declared[i].file_scope) {
            variables_.push_back({.name = parameters[i].name,
                                  .position = parameters[i].position,
                                  .scope = index_.scope_at(parameters[i].position)});
        }
    }
    // A name that leaks into the scope around is one variable: the inner scope's row.
    std::ranges::sort(variables_, [](const Variable& a, const Variable& b) {
        return a.position != b.position ? a.position < b.position : a.scope > b.scope;
    });
    const auto repeats = std::ranges::unique(variables_, {}, &Variable::position);
    variables_.erase(repeats.begin(), repeats.end());

    std::ranges::sort(members_, {}, &Member::position);

    uses_.reserve(captures.uses.size());
    for (const auto& u : captures.uses) {
        if (std::ranges::binary_search(members_, u.position, {}, &Member::position)) {
            continue;
        }
        Use use{
            .name = u.name, .position = u.position, .write = u.write, .rename = u.traits.rename};
        if (const auto* d = index_.followed(u.name, u.position)) {
            const auto row = static_cast<std::size_t>(d - definitions.data());
            use.variable = variable_at(variables_, sites[row].position);
        }
        if (u.definition && use.variable != kNoVariable &&
            variables_[use.variable].position == u.position) {
            variables_[use.variable].member = u.traits.member;
            variables_[use.variable].labelled = u.traits.labelled;
            variables_[use.variable].from_outer = u.traits.from_outer;
        }
        uses_.push_back(use);
    }
    for (const auto& u : captures.type_uses) {
        Use use{.name = u.name, .position = u.position, .write = u.write, .rename = {}};
        if (const auto* d = types.followed(u.name, u.position)) {
            const auto row = static_cast<std::size_t>(d - parameters.data());
            use.variable = variable_at(variables_, declared[row].position);
        }
        uses_.push_back(use);
    }
    std::ranges::sort(uses_, {}, &Use::position);
    for (auto& v : variables_) {
        const auto begin = index_.scopes()[v.scope].begin;
        if (v.from_outer && begin > 0) {
            const auto* d = index_.followed(v.name, begin - 1);
            v.outer =
                d == nullptr
                    ? kNoVariable
                    : variable_at(variables_,
                                  sites[static_cast<std::size_t>(d - definitions.data())].position);
        }
    }
    const auto names = [](const std::vector<LocalCaptures::Use>& from, std::vector<Name>& to) {
        std::ranges::transform(from, std::back_inserter(to), [](const LocalCaptures::Use& u) {
            return Name{.name = u.name, .position = u.position};
        });
    };
    names(captures.unsure, unsure_);
    names(captures.labels, labels_);
}

const LocalNames::Use* LocalNames::at(std::uint32_t offset) const {
    return around(uses_, offset);
}

const LocalNames::Member* LocalNames::member_at(std::uint32_t offset) const {
    return around(members_, offset);
}

std::vector<std::uint32_t> LocalNames::visible(std::uint32_t offset) const {
    std::vector<std::uint32_t> out;
    std::vector<bool> taken(variables_.size());
    const auto scopes = index_.scopes();
    const auto definitions = index_.definitions();
    const auto sites = index_.declarations();
    for (auto scope = index_.scope_at(offset);; scope = scopes[scope].parent) {
        const auto here =
            std::ranges::equal_range(definitions, scope, {}, &LocalsIndex::Definition::scope);
        for (auto d = here.begin(); d != here.end();) {
            const auto name = d->name;
            const auto* meant = index_.followed(name, offset);
            if (meant != nullptr) {
                const auto row = static_cast<std::size_t>(meant - definitions.data());
                const auto variable = variable_at(variables_, sites[row].position);
                if (variable != kNoVariable && !taken[variable]) {
                    taken[variable] = true;
                    out.push_back(variable);
                }
            }
            d = std::find_if_not(d, here.end(),
                                 [&](const LocalsIndex::Definition& o) { return o.name == name; });
        }
        if (scope == 0) {
            return out;
        }
    }
}

} // namespace ulsp::analysis::parse
