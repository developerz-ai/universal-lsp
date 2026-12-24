// Constructors: the call that runs one from another (`super(1)`, C#'s `: base(1)`, `: this()`)
// and how many arguments each takes, which tells a class's constructors apart.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CONSTRUCTORS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CONSTRUCTORS_HPP

#include "analysis/parse/query_runner.hpp"

#include <string>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// How `name`, the name of a call, is written in the facts when it is a keyword.
struct ConstructorCall {
    /// `super` or `this`, C#'s `base`; of a class's head (`class Sub : Base(1)`), whose
    /// arguments are the name, `super`. Empty: `name` calls something else.
    std::string_view name;
    /// kBaseConstructor or kOwnConstructor, and how many arguments: `?super/1`. No number
    /// where a spread one (`...args`) hides it.
    std::string receiver;
};

ConstructorCall constructor_call(TSNode name);

/// Defs::static_parameters of the definition at `node`: a Java static method's (`fixed`)
/// erased ones, else what tells constructors apart. Empty: not told.
std::string parameters_told(std::string_view language, TSNode node, bool fixed,
                            std::string_view source);

/// The languages whose facts say it (Defs::static_parameters): a class of theirs may have
/// several constructors.
inline bool counts_parameters(std::string_view language) noexcept {
    return language == "java" || language == "csharp" || language == "kotlin";
}

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CONSTRUCTORS_HPP
