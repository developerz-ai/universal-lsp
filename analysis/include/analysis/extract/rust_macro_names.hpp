// The Rust macros nearly every crate uses, which the engine knows by name since it
// expands none: they write no item into the block that calls them, so what else is in
// the block stays certain, and all but one take expressions, so what they are given
// is read as it is outside of a macro.
#ifndef ULSP_ANALYSIS_EXTRACT_RUST_MACRO_NAMES_HPP
#define ULSP_ANALYSIS_EXTRACT_RUST_MACRO_NAMES_HPP

#include <string_view>

namespace ulsp::analysis::extract {

/// `println`, `info`, `bail`: a macro of `std`, or of a crate rust_macro_crate() names,
/// that writes no item. Any other may write one: `thread_local!` and `include!` do. The
/// resolver finds out whether the workspace has another of the name.
bool rust_known_macro(std::string_view name) noexcept;

/// `println`, `assert_eq`: a macro std puts in scope everywhere. A glob never replaces
/// one: rustc refuses the use as ambiguous (E0659).
bool rust_std_macro(std::string_view name) noexcept;

/// A known macro whose arguments are expressions; `select!` has a syntax of its own.
bool rust_expression_macro(std::string_view name) noexcept;

/// `std`, `tracing`: a crate whose macros of these names are the known ones.
bool rust_macro_crate(std::string_view name) noexcept;

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_RUST_MACRO_NAMES_HPP
