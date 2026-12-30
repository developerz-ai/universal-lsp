// What `cls` is in Python: a parameter by no more than its name. The first one of a method is the
// class it is called on, as `self` is the object; any other is a class that somebody hands on.
#ifndef ULSP_ANALYSIS_EXTRACT_PYTHON_CLS_HPP
#define ULSP_ANALYSIS_EXTRACT_PYTHON_CLS_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::extract {

inline constexpr std::string_view kCls = "cls";
/// The receiver of `side` in `type(box).side = 1`: a class that the statement does not name.
inline constexpr std::string_view kClassOfIt = "?class";

/// The class that `cls` is in the code of definition `enclosing`, or one below it: the class around
/// the method that has it for its first parameter. kNone where it is anything else: a variable, a
/// parameter further back or of a `@staticmethod`, or of a function in the method.
std::uint32_t class_of_cls(const FileFacts& facts, std::uint32_t enclosing);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_PYTHON_CLS_HPP
