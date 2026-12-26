#include "analysis/index/beside_code.hpp"

namespace ulsp::analysis::index {

using graph::NodeKind;

bool is_document(std::string_view language) noexcept {
    return language == "markdown";
}

bool is_style_sheet(std::string_view language) noexcept {
    return language == "css" || language == "scss";
}

bool in_document(const SymbolTable& table, Row row) noexcept {
    return is_document(table.language(row)) || (table.flags[row] & symbol_flags::quoted) != 0;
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
