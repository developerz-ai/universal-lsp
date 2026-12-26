// What stands beside the code: a document's headings and the snippets in its fences, a
// table of a TOML file, a key of a YAML one. It explains or sets up what the code does, so
// an answer shows it after the code that matches, and never calls it unused.
#ifndef ULSP_ANALYSIS_INDEX_BESIDE_CODE_HPP
#define ULSP_ANALYSIS_INDEX_BESIDE_CODE_HPP

#include "analysis/index/symbol_table.hpp"

#include <string_view>

namespace ulsp::analysis::index {

/// A language to be read, not run: Markdown.
bool is_document(std::string_view language) noexcept;

/// A language that says how pages look: CSS, SCSS. A class has a rule in it for each state and
/// screen, and each rule is a definition.
bool is_style_sheet(std::string_view language) noexcept;

/// A definition of a document: a Markdown heading, or code in one of its fences. Or of a
/// program that code quotes in a string, which is no more a part of the one around it.
bool in_document(const SymbolTable& table, Row row) noexcept;

/// A key of a data file (YAML, JSON, TOML, OpenAPI): a field that belongs to no
/// type. It says what a value is, not what the code does.
bool data_key(const SymbolTable& table, Row row) noexcept;

/// Either, or a titled part of any other file.
bool beside_code(const SymbolTable& table, Row row) noexcept;

} // namespace ulsp::analysis::index

#endif // ULSP_ANALYSIS_INDEX_BESIDE_CODE_HPP
