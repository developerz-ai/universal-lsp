// What the standard library's holders give, by their spelled types. Nothing here
// asks whether `std` is the standard library's: the caller has
// (CppLookup::standard).
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_STANDARD_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_STANDARD_HPP

#include <string>
#include <string_view>

namespace ulsp::analysis::resolve {

/// What `step` (extract/cpp_types.hpp) makes of a value of the type `type`;
/// empty when that is not told here.
std::string standard_step(std::string_view type, std::string_view step);

/// `std::unique_ptr<S>` for `std::make_unique<S>`; empty for another name.
std::string standard_made(std::string_view maker);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_STANDARD_HPP
