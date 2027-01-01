#ifndef ULSP_ANALYSIS_EXTRACT_CSHARP_TYPE_IDENTITY_HPP
#define ULSP_ANALYSIS_EXTRACT_CSHARP_TYPE_IDENTITY_HPP

#include "analysis/extract/vocabulary.hpp"

#include <tree_sitter/api.h>

#include <string>
#include <string_view>

namespace ulsp::analysis::extract {

// A member ref whose syntax supplies an instance's type (an initializer or property pattern).
inline constexpr std::string_view kCSharpInstance = "instance:";

// Internal C# paths: `Shop.Outer`1.Till`0`. Namespace segments carry no arity
// on declarations. An empty key means the syntax did not establish an identity.
std::string csharp_declaration(TSNode declaration, std::string_view source);
std::string csharp_type(TSNode syntax, std::string_view source);
std::string csharp_reference(TSNode name, std::string_view source);
std::string csharp_ref_identity(TSNode name, TSNode owner, RefContext context,
                                std::string_view source);
std::string csharp_written(std::string_view text);
std::string csharp_unqualified(std::string_view key);
std::string_view csharp_leaf(std::string_view key);
bool csharp_matches(std::string_view declaration, std::string_view requested);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_CSHARP_TYPE_IDENTITY_HPP
