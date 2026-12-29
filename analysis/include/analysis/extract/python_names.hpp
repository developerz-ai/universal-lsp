// What binds a name at the top of a Python module. Its statements run in their order and each binds
// the name again, an `import *` too where its module has it: what the name means is told by the
// ones that can be the last to do so (resolve::PythonNames goes through them).
#ifndef ULSP_ANALYSIS_EXTRACT_PYTHON_NAMES_HPP
#define ULSP_ANALYSIS_EXTRACT_PYTHON_NAMES_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract {

/// A statement that binds a name at the top of a module.
struct TopBinding {
    enum class By : std::uint8_t { definition, import, star };

    By by = By::definition;
    std::uint32_t row = kNone;  // of FileFacts::defs or imports
    std::uint32_t name = kNone; // of an import: the place in Imports::bound_names
    /// Where the statement ends. kNone: in a function that says `global run`, which may run at any
    /// time.
    std::uint32_t end = kNone;
    /// It runs whatever else does. An indented one may not: `except ImportError:`.
    bool sure = false;
};

TopBinding bound_by_definition(const FileFacts& facts, std::uint32_t def);
/// By import `row`, whose name in Imports::bound_names is at `name`.
TopBinding bound_by_import(const FileFacts& facts, std::uint32_t row, std::uint32_t name);
/// Whether that name is one of the module, and not a function's own.
bool bound_at_top(const FileFacts& facts, std::uint32_t name);

/// All that may bind `name` at the top of the module, each `import *` too, in their order.
std::vector<TopBinding> top_bindings(const FileFacts& facts, std::string_view name);
void in_order(std::vector<TopBinding>& bindings);

/// Whether more than one of them does, and not all are definitions. False in another language.
bool bound_by_others_too(const FileFacts& facts, std::string_view name);

/// By which place of the module the code at `at`, in definition `enclosing`, finds its names bound:
/// kNone, all of it, for the body of a function, which runs once the module is read.
std::uint32_t runs_at(const FileFacts& facts, std::uint32_t at, std::uint32_t enclosing);

/// Each name that not one statement alone binds, or one that may not run, by name, with those that
/// can be the last in words: where these are the same in two versions of a file, so is what it has
/// by the name, as far as the file says it.
std::vector<std::pair<std::string_view, std::string>> names_bound_again(const FileFacts& facts);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_PYTHON_NAMES_HPP
