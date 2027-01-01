#include "index/contracts.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "index/name_subject.hpp"

#include <algorithm>

namespace ulsp::indexer {

using analysis::extract::FileFacts;
using analysis::index::Row;
using analysis::index::SymbolTable;

namespace {

std::string_view name_in(std::string_view member) {
    return member.substr(0, member.find('('));
}

/// Whether method `def`, called `name`, is `member`, `Less` or `String()(string)`; also where
/// nobody can say what it takes.
bool is_member(const FileFacts& facts, std::uint32_t def, std::string_view name,
               std::string_view member) {
    if (name != name_in(member)) {
        return false;
    }
    const auto takes = facts.parameters_of(def);
    return facts.defs.kind[def] == analysis::extract::DefKind::method &&
           (facts.defs.modifiers[def] & analysis::extract::modifier::static_) == 0 &&
           (takes.empty() || takes.starts_with(member.substr(name.size())));
}

bool is_member(const IndexSnapshot& snap, Row row, std::string_view name, std::string_view member) {
    return is_member(snap.files()[snap.row_file(row)]->extracted->surface(), snap.row_def(row),
                     name, member);
}

/// Whether `type` has a method beside `row` that is `member`.
bool has_beside(const IndexSnapshot& snap, Row row, Row type, std::string_view member) {
    const auto& t = snap.symbols();
    return std::ranges::any_of(snap.exact(name_in(member)), [&](Row each) {
        return each != row && t.language(each) == t.language(type) &&
               is_member(snap, each, t.name(each), member) && type_of_member(snap, each) == type;
    });
}

} // namespace

std::string_view contract_of(const IndexSnapshot& snap, Row row) {
    return contract_of(snap, row, snap.symbols().name(row));
}

std::string_view contract_of(const IndexSnapshot& snap, Row row, std::string_view name) {
    const auto* language = snap.languages().find(snap.symbols().language(row));
    if (language == nullptr) {
        return {};
    }
    for (const auto& contract : language->rules().receivers.contracts) {
        if (std::ranges::none_of(contract.members, [&](const std::string& member) {
                return is_member(snap, row, name, member);
            })) {
            continue;
        }
        const Row type = type_of_member(snap, row);
        if (type != SymbolTable::kNoRow &&
            std::ranges::all_of(contract.members, [&](const std::string& member) {
                return is_member(snap, row, name, member) || has_beside(snap, row, type, member);
            })) {
            return contract.of;
        }
    }
    return {};
}

std::string_view contract_of(const analysis::parse::Language& language, const FileFacts& facts,
                             std::uint32_t def, std::string_view name) {
    const auto type_of = [&](std::uint32_t each) {
        const auto full = facts.str(facts.defs.qualified_name[each]);
        return full.substr(0, full.size() -
                                  std::min(full.size(), facts.str(facts.defs.name[each]).size()));
    };
    const auto type = type_of(def);
    for (const auto& contract : language.rules().receivers.contracts) {
        const auto is_it = [&](const std::string& member) {
            return is_member(facts, def, name, member);
        };
        const auto has = [&](const std::string& member) {
            for (std::uint32_t each = 0; each < facts.defs.size(); ++each) {
                if (each != def &&
                    is_member(facts, each, facts.str(facts.defs.name[each]), member) &&
                    type_of(each) == type) {
                    return true;
                }
            }
            return is_it(member);
        };
        if (!type.empty() && std::ranges::any_of(contract.members, is_it) &&
            std::ranges::all_of(contract.members, has)) {
            return contract.of;
        }
    }
    return {};
}

} // namespace ulsp::indexer
