// The bytes an `edit_symbol` changes: which part of the file is the symbol's, by what belongs
// to it (analysis/extract/def_extents.hpp), and how the caller's text goes in its place.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_SYMBOL_EDIT_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_SYMBOL_EDIT_HPP

#include "engine/edit/definition_guard.hpp"

#include <cstdint>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::mcp::detail {

struct SymbolEdit {
    std::string op;   // edit_symbol's
    std::string text; // the caller's
};

struct PlannedEdit {
    std::vector<edit::TextEdit> edits;
    edit::Aim aim;
    /// For the answer: what of the symbol goes although the text does not say so.
    std::string notes;
    /// Not empty: why there is no edit that is certain to change this definition alone.
    std::string refused;
    /// Not empty: what of the text would be in another definition than the one it is put beside
    /// or in the place of, however its lines are indented.
    std::string astray{};
};

/// Of definition `before.extents.row`. `replace_signature` needs it to have one.
PlannedEdit plan_symbol_edit(const analysis::parse::LanguageRegistry& languages,
                             const analysis::parse::Language& language,
                             const edit::Definitions& before, SymbolEdit asked,
                             const std::stop_token& stop);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_SYMBOL_EDIT_HPP
