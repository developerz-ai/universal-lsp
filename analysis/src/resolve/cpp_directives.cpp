// The using-directives of a translation unit: what each nominates, and where
// it holds.
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "lookup.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::CppScope;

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
        FileId file;
        std::uint32_t row;
    };

    std::vector<Row> rows;
    for (const auto file : unit_->tu.files()) {
        const auto& table = rec(file).surface().namespace_directives;
        for (std::uint32_t i = 0; i < table.size(); ++i) {
            // In a class body it is ill-formed; in another file's block it
            // ends there.
            if (table.scope_kind[i] < CppScope::type ||
                (file == root_ && table.scope_kind[i] == CppScope::block)) {
                rows.push_back({unit_->tu.first_in(file, table.statement[i].end), file, i});
            }
        }
    }
    std::ranges::sort(rows, {}, &Row::point);
    unit_->directives_read = true;
    for (const auto& row : rows) {
        const auto& record = rec(row.file);
        const auto& facts = record.surface();
        const auto& table = facts.namespace_directives;
        const From from{.file = row.file,
                        .offset = table.statement[row.row].begin,
                        .point = unit_->tu.first_in(row.file, table.statement[row.row].begin),
                        .owner =
                            std::string(ws_.strings.str(record.cpp_owners->directives[row.row])),
                        .depth = 0};
        auto scopes = resolve_path(facts.str(table.name[row.row]), from);
        const bool uncertain = scopes.uncertain || unit_->opaque || facts.syntax_errors;
        for (auto& scope : scopes.found) {
            if (scope.type.empty()) {
                out.push_back({.file = row.file,
                               .scope = table.scope[row.row],
                               .kind = table.scope_kind[row.row],
                               .point = row.point,
                               .statement = from.offset,
                               .owner = from.owner,
                               .target = std::move(scope.space),
                               .uncertain = uncertain});
            }
        }
    }
    return out;
}

} // namespace ulsp::analysis::resolve
