// Which definitions a Rust reference may land on, and what the edge to one is. Rust's
// macros, types and values are three spaces of names.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_RUST_KINDS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_RUST_KINDS_HPP

#include "analysis/extract/vocabulary.hpp"
#include "analysis/graph/vocabulary.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::resolve {

/// accepts() for Rust, whose macros, types and values are three spaces of names. A
/// function that is a macro (`#[proc_macro]`) is one by its crate, not by its kind.
bool rust_accepts(extract::RefContext context, extract::DefKind kind) noexcept;

/// `Buffer<LIMIT>`, `Shape::Square { side }`: where a type is written and none has the
/// name, a value of that kind may.
bool rust_value_as_type(extract::RefContext context, extract::DefKind kind) noexcept;

/// The name is one of a macro: `m!()`, `#[m]`.
bool rust_macro_name(extract::RefContext context) noexcept;

/// `Config`, as a type is spelled; `CONFIG` is a constant.
bool rust_type_name(std::string_view name) noexcept;

/// `Vec`, `drop`: std's own, where nothing nearer has the name.
bool rust_prelude_name(std::string_view name) noexcept;

/// `type`, `dyn`: a word that is a name only as `r#type`, in `edition` (0: not known).
bool rust_reserved(std::string_view name, std::uint16_t edition) noexcept;

/// A reference of kind `edge` that lands on a `kind`: a macro is called, a constant or a variant is
/// read however it is spelled (`Shape::Circle(1)`, `Shape::Square { side }`, `[u8; MAX]`), and a
/// type used as a value (`struct Marker;`) is referenced.
graph::EdgeKind rust_edge(graph::EdgeKind edge, extract::DefKind kind) noexcept;

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RUST_KINDS_HPP
