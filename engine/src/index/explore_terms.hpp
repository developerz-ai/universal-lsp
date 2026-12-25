#ifndef ULSP_ENGINE_SRC_INDEX_EXPLORE_TERMS_HPP
#define ULSP_ENGINE_SRC_INDEX_EXPLORE_TERMS_HPP

#include <string_view>

namespace ulsp::indexer {

/// English that says nothing of what is asked about: `what`, `calls`.
bool is_filler(std::string_view word);

/// `src/a.py:Till.run`: the path before the name, or before a line; all of `t` for a path
/// alone.
std::string_view path_part(std::string_view t);

/// Whether `term` is written as only code is: `openPool`, `open_pool`, `V8`. A definition of that
/// very name is what it means. Any other word of a question is English first: `pool`, and
/// `Node` too, which may be a product.
bool written_as_code(std::string_view term);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_EXPLORE_TERMS_HPP
