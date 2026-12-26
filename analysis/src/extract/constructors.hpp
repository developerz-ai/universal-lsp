// Constructors: the call that runs one from another (`super(1)`, C#'s `: base(1)`, `: this()`)
// and how many arguments each takes, which tells a class's constructors apart.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CONSTRUCTORS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CONSTRUCTORS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/text_ref.hpp"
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
    /// The arguments are the name: their `(` alone is where it stands, for what is behind it
    /// are uses of other names.
    bool head = false;
};

/// Scala has no word for it in its grammar: `this(1)` calls the name `this`.
ConstructorCall constructor_call(std::string_view language, TSNode name, std::string_view source);

/// Where the call by `name` stands: `name`, but for a head's.
Range place_of(const ConstructorCall& call, TSNode name, std::string_view source, parse::Cut cut);

/// How many arguments the constructor at `node` takes, or the enum's constant passes
/// (FileFacts::arguments_of), where a class may have several constructors: Java, C#, Kotlin,
/// Scala. Empty: not told, or none of these.
std::string arguments_told(std::string_view language, TSNode node, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CONSTRUCTORS_HPP
