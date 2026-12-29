// What gives a Python module a name. Its statements run in their order, and a later one binds the
// name again: an `import *` whatever its module has, which that module says, and of a library
// nobody here.
#ifndef ULSP_ANALYSIS_EXTRACT_PYTHON_NAMES_HPP
#define ULSP_ANALYSIS_EXTRACT_PYTHON_NAMES_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract {

/// Where the last of `defs` and `imports`, statements that bind one name at the top of the module,
/// ends that runs whatever else does; 0 where none of them has to. An indented one may not run:
/// `except ImportError:`.
std::uint32_t bound_for_good(const FileFacts& facts, std::span<const std::uint32_t> defs,
                             std::span<const std::uint32_t> imports);

/// Import `i` runs whatever else does.
inline bool runs_for_good(const FileFacts& facts, std::uint32_t i) {
    return facts.imports.range[i].start_col == 0;
}

/// The `import *` of a Python module that may give it `name` after whatever else does, in the
/// order they run. None of a `_name`, which takes an `__all__`, and in another language.
std::vector<std::uint32_t> stars_over(const FileFacts& facts, std::string_view name);

/// Each name that has any of those in the module that binds it, and how many, by name.
std::vector<std::pair<std::string_view, std::uint32_t>> names_under_stars(const FileFacts& facts);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_PYTHON_NAMES_HPP
