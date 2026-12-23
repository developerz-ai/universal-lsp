#include "analysis/index/beside_code.hpp"

namespace ulsp::analysis::index {

using graph::NodeKind;

bool in_document(const SymbolTable& table, Row row) noexcept {
    return table.language(row) == "markdown";
}

bool data_key(const SymbolTable& table, Row row) noexcept {
    const auto keeps = [&](Row r) { return table.kind[r] == NodeKind::field; };
    if (!keeps(row)) {
        return false;
    }
    const auto parent = table.parent[row];
    return parent == SymbolTable::kNoRow || keeps(parent) ||
           table.kind[parent] == NodeKind::section ||
           // `defaults: &defaults`: a key with an anchor is a variable.
           (table.language(row) == "yaml" && table.kind[parent] == NodeKind::variable);
}

bool beside_code(const SymbolTable& table, Row row) noexcept {
    return in_document(table, row) || table.kind[row] == NodeKind::section || data_key(table, row);
}

} // namespace ulsp::analysis::index
