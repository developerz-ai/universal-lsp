// The items of Python's `from app import lamp, till`, some of which are taken from another module
// once a file has moved: a statement for each, in the order that they had.
#ifndef ULSP_ENGINE_SRC_EDIT_PYTHON_ITEMS_HPP
#define ULSP_ENGINE_SRC_EDIT_PYTHON_ITEMS_HPP

#include "analysis/extract/file_facts.hpp"
#include "edit/python_statement.hpp"
#include "engine/edit/text_edit.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::edit::detail {

/// What an item says after the move.
struct TakenItem {
    std::string module; // as the statement writes it
    std::string said;   // `till`, `desk as till`
    bool moves = false; // else it stays with the module that it was taken from
};

/// The edits that take each of `statement`'s items as `to` has it, one for each: what stands at
/// `range` of `text`. Items that follow one another and are of one module stay in one statement,
/// and the next module begins a statement behind it: Python imports in this order, and of two
/// items with one name the last one has it. Whatever else stands between them, a comment too,
/// stays beside its item. All that a split writes is one edit: a part of it would not parse.
std::vector<TextEdit> take_items(std::string_view text, analysis::extract::Span range,
                                 const ImportStatement& statement, std::span<const TakenItem> to);

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_PYTHON_ITEMS_HPP
