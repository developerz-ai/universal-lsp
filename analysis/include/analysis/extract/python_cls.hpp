// What `cls` is in Python: a parameter by no more than its name. The first one of a method is what
// it is called on, a class or as `self` is the object, whose attributes are the class's as well;
// any other is a class that somebody hands on. Which one is the first: src/extract/called_on.hpp.
#ifndef ULSP_ANALYSIS_EXTRACT_PYTHON_CLS_HPP
#define ULSP_ANALYSIS_EXTRACT_PYTHON_CLS_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::extract {

inline constexpr std::string_view kCls = "cls";
/// The receiver of `side` in `type(box).side = 1`: a class that the statement does not name.
inline constexpr std::string_view kClassOfIt = "?class";

/// The class whose members `cls` has in the code of definition `enclosing`, or one below it: the
/// one around the method that is called on it (Params::kCalledOn). kNone where it is anything else:
/// a variable, a parameter further back, of a `@staticmethod` or of a function in the method.
std::uint32_t class_of_cls(const FileFacts& facts, std::uint32_t enclosing);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_PYTHON_CLS_HPP
