#include "index/contracts.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "index/name_subject.hpp"

#include <algorithm>

namespace ulsp::indexer {

using analysis::index::Row;
using analysis::index::SymbolTable;

namespace {

std::string_view name_in(std::string_view member) {
    return member.substr(0, member.find('('));
}

/// Whether method `row` is `member`, `Less` or `String()(string)`; also where nobody can say what
/// it takes.
bool is_member(const IndexSnapshot& snap, Row row, std::string_view member) {
    const auto name = name_in(member);
    if (snap.symbols().name(row) != name) {
        return false;
    }
    const auto& facts = snap.files()[snap.row_file(row)]->extracted->surface();
    const auto def = snap.row_def(row);
    const auto takes = facts.parameters_of(def);
    return facts.defs.kind[def] == analysis::extract::DefKind::method &&
           (facts.defs.modifiers[def] & analysis::extract::modifier::static_) == 0 &&
           (takes.empty() || takes.starts_with(member.substr(name.size())));
}

/// Whether `type` has a method that is `member`.
bool has(const IndexSnapshot& snap, Row type, std::string_view member) {
    const auto& t = snap.symbols();
    return std::ranges::any_of(snap.exact(name_in(member)), [&](Row row) {
        return t.language(row) == t.language(type) && is_member(snap, row, member) &&
               type_of_member(snap, row) == type;
    });
}

} // namespace

std::string_view contract_of(const IndexSnapshot& snap, Row row) {
    const auto* language = snap.languages().find(snap.symbols().language(row));
    if (language == nullptr) {
        return {};
    }
    for (const auto& contract : language->rules().receivers.contracts) {
        if (std::ranges::none_of(contract.members, [&](const std::string& member) {
                return is_member(snap, row, member);
            })) {
            continue;
        }
        const Row type = type_of_member(snap, row);
        if (type != SymbolTable::kNoRow &&
            std::ranges::all_of(contract.members, [&](const std::string& member) {
                return has(snap, type, member);
            })) {
            return contract.of;
        }
    }
    return {};
}

} // namespace ulsp::indexer
