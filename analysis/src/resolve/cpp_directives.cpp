// The using-directives of a translation unit: what each nominates, and where
// it holds.
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <functional>
#include <limits>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::CppScope;

namespace {

constexpr TuPoint kEnd{std::numeric_limits<std::uint32_t>::max(),
                       std::numeric_limits<std::uint32_t>::max()};

} // namespace

bool CppLookup::applies(const CppDirective& directive, const From& at) const {
    if (directive.point > at.point || excluded(directive.file, directive.statement, at)) {
        return false;
    }
    if (directive.kind == CppScope::block) {
        return directive.file == at.file && directive.scope.begin <= at.offset &&
               at.offset < directive.scope.end;
    }
    // One in an unnamed namespace too: what that holds shows around it.
    return cpp_encloses(directive.owner, at.owner);
}

bool CppLookup::unsure(const CppDirective& directive, const From& at) const {
    return directive.uncertain || in_conditional(directive.file, directive.statement, at);
}

const std::vector<CppDirective>& CppLookup::directives() {
    auto& out = unit_->directives;
    if (unit_->directives_read) {
        return out; // while being built: the ones before, which is all that counts
    }

    struct Row {
        TuPoint point;
        TuPoint begin;
        FileId file;
        std::uint32_t row;
    };

    std::vector<Row> rows;
    for (const auto file : unit_->tu.files()) {
        const auto& table = *rec(file).surface().namespace_directives;
        for (std::uint32_t i = 0; i < table.size(); ++i) {
            // In a class body it is ill-formed; in another file's block it
            // ends there.
            if (table.scope_kind[i] < CppScope::type ||
                (file == root_ && table.scope_kind[i] == CppScope::block)) {
                // A header with no guard says it again, and may mean another then.
                const auto ends = unit_->tu.reads(file, table.statement[i].end, kEnd);
                const auto begins = unit_->tu.reads(file, table.statement[i].begin, kEnd);
                for (std::size_t r = 0; r < ends.size(); ++r) {
                    rows.push_back({ends[r], begins[r], file, i});
                }
            }
        }
    }
    std::ranges::sort(rows, {}, &Row::point);
    unit_->directives_read = true;
    std::set<std::tuple<FileId, std::uint32_t, std::string>> said;
    for (const auto& row : rows) {
        ws_.candidates_examined.step();
        const auto& record = rec(row.file);
        const auto& facts = record.surface();
        const auto& table = *facts.namespace_directives;
        const From from{.file = row.file,
                        .offset = table.statement[row.row].begin,
                        .point = row.begin,
                        .owner =
                            std::string(ws_.strings.str(record.cpp_owners->directives[row.row])),
                        .depth = 0};
        auto scopes = resolve_path(facts.str(table.name[row.row]), from);
        const bool uncertain = scopes.uncertain || unit_->opaque || facts.syntax_errors;
        for (auto& scope : scopes.found) {
            if (scope.opener && scope.space.empty()) {
                continue; // what it opens is in view without the directive
            }
            if (scope.type.empty() && said.emplace(row.file, from.offset, scope.space).second) {
                out.push_back({.file = row.file,
                               .scope = table.scope[row.row],
                               .kind = table.scope_kind[row.row],
                               .point = row.point,
                               .statement = from.offset,
                               .owner = from.owner,
                               .target = std::move(scope.space),
                               .uncertain = uncertain});
                const auto& added = out.back();
                const auto at = static_cast<std::uint32_t>(out.size() - 1);
                if (added.kind <= CppScope::anonymous) {
                    unit_->directives_in[added.owner].push_back(at);
                }
                const std::string shows(cpp_common(added.owner, added.target));
                unit_->directives_showing[shows].push_back(at);
            }
        }
    }
    return out;
}

std::vector<CppLookup::Nominated> CppLookup::shown_in(const std::string& space, const From& at) {
    const auto& all = directives();
    std::vector<Nominated> out;
    const auto rows = unit_->directives_showing.find(space);
    if (rows == unit_->directives_showing.end()) {
        return out;
    }
    for (const auto row : rows->second) {
        ws_.candidates_examined.step();
        if (applies(all[row], at)) {
            out.push_back({.space = all[row].target, .unsure = unsure(all[row], at)});
        }
    }
    return out;
}

void CppLookup::search_nominated(std::vector<Nominated> spaces, Spaces seen, const From& at,
                                 const std::function<bool(Nominated&)>& search) {
    const auto& all = directives();
    std::ranges::reverse(spaces); // the next is the last
    while (!spaces.empty()) {
        auto in = std::move(spaces.back());
        spaces.pop_back();
        if (!seen.insert(in.space).second) {
            continue; // two namespaces may nominate each other
        }
        ws_.candidates_examined.step();
        if (!search(in)) {
            continue;
        }
        const auto rows = unit_->directives_in.find(in.space);
        if (rows == unit_->directives_in.end()) {
            continue;
        }
        for (auto row = rows->second.rbegin(); row != rows->second.rend(); ++row) {
            const auto& directive = all[*row];
            ws_.candidates_examined.step();
            if (directive.point <= at.point && !excluded(directive.file, directive.statement, at)) {
                spaces.push_back(
                    {.space = directive.target, .unsure = in.unsure || unsure(directive, at)});
            }
        }
    }
}

} // namespace ulsp::analysis::resolve
