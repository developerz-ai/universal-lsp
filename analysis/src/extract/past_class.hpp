// Python: the code of a class's body that does not see the names the body binds. A `lambda` and a
// comprehension there are functions, and a function looks past the class around it:
//
//     size = 1
//     class Box:
//         size = 2
//         first = lambda self: size            # 1
//         second = [size for _ in range(size)]  # 1 each, twice
//
// What is read before one is entered is read in the body: the default of a parameter, and the first
// iterable of a comprehension. So it is with the head of a method, `def h(self, n=lambda: size)`.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_PAST_CLASS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_PAST_CLASS_HPP

#include "analysis/parse/locals.hpp"

#include <tree_sitter/api.h>

#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// Those parts of a file, in order and none in another. Of a class below another in one of them
/// too. Few files have one, and only those are walked.
std::vector<TSNode> past_class(TSNode root, const parse::LocalsIndex& locals,
                               std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_PAST_CLASS_HPP
