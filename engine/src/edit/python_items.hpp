// The items of Python's `from app import lamp, till`, as they stand in the text: what is to be
// removed where some of them are taken from somewhere else.
#ifndef ULSP_ENGINE_SRC_EDIT_PYTHON_ITEMS_HPP
#define ULSP_ENGINE_SRC_EDIT_PYTHON_ITEMS_HPP

#include "analysis/extract/file_facts.hpp"
#include "edit/python_statement.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::edit::detail {

class ItemLines {
public:
    /// `range` of `text` is the statement, and `items` are its own. They outlive this.
    ItemLines(std::string_view text, analysis::extract::Span range,
              const std::vector<ImportItem>& items)
        : text_(text), range_(range), items_(items) {}

    /// The line of an item that has one for itself, as in a bracket that goes over several.
    struct Own {
        analysis::extract::Span whole; // empty: it shares its line
        std::string comment;
    };

    Own of(const ImportItem& item) const;

    /// What to remove so that the items of `stay`, of which there is one, are left: each other with
    /// its line where it has one for itself, else with one comma, and no comment. In their order,
    /// and none meets another.
    std::vector<analysis::extract::Span>
    taken_out(const std::vector<const ImportItem*>& stay) const;

private:
    std::uint32_t behind_comma(std::uint32_t at) const;
    std::uint32_t from_comma(std::uint32_t at) const;

    std::string_view text_;
    analysis::extract::Span range_;
    const std::vector<ImportItem>& items_;
};

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_PYTHON_ITEMS_HPP
