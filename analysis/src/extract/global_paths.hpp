// Whether a `::` starts a path at the top, or joins it to what stands before it.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_GLOBAL_PATHS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_GLOBAL_PATHS_HPP

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// Where a language has `::f()`, `::a::g()` from the global namespace.
enum class GlobalPath : std::uint8_t {
    none,
    cpp,         // a space before the `::` says nothing, `a ::f()` is `a::f()`
    rust,        // nor here
    after_space, // Ruby: `raise ::Foo` hands one on, `Shop::Foo` has no space
};

/// Whether the `::` at `at` follows nothing it could qualify. In C++ and Rust stands before it an
/// operator or a word of the language, `const ::Till &`, which is no scope, or else a name, of
/// which nothing is said.
bool starts_global(std::string_view s, std::uint32_t at, GlobalPath how);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_GLOBAL_PATHS_HPP
