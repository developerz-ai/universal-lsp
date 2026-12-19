// What the attributes of a Rust item say about whether it is built, and where a
// macro may write items nobody sees.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_RUST_ATTRIBUTES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_RUST_ATTRIBUTES_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <memory_resource>
#include <string>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// `item` may be left out of the build: an attribute written before it, or an inner
/// one at the head of its body, is `#[cfg(..)]`, a `#[cfg_attr(..)]` that can apply
/// one (anywhere in its list, nested ones too), or a `#[test]`/`#[bench]` that only
/// `cfg(test)` builds. An attribute macro is taken to keep its item.
bool rust_conditional(TSNode item, std::string_view source);

/// What a `#[path = ".."]` before `item`, a `mod`, does to its file.
enum class RustPath : std::uint8_t {
    none,
    /// Written on its own or applied by a `cfg_attr`: its file, and those of the
    /// modules in it, are not where the layout puts them.
    elsewhere,
    /// Only `#[path = "name.rs"]` or `"name/mod.rs"`: the layout's file, where the
    /// path is read from the module's own directory (the resolver knows where).
    beside,
};

RustPath rust_relocated(TSNode item, std::string_view source);

/// The module the visibility of `item` shows it in, as a path: `self` for
/// `pub(self)` and `pub(in self)`, `super` for `pub(super)`, `crate::a` for
/// `pub(in crate::a)`. Empty when it shows it to the whole crate or beyond (`pub`,
/// `pub(crate)`, `pub(in crate)`), or has none. Read from the syntax, comments left out.
std::string rust_restriction(TSNode item, std::string_view source);

/// FileFacts::macro_blocks and macro_names: each block that calls a macro where an
/// item may stand, as a statement, with the name when it may be a standard macro that
/// writes no item (`println!`, `vec!`, ...): the resolver decides whether it is.
void rust_macro_blocks_into(FileFacts& facts, TSNode root, std::string_view source,
                            std::pmr::memory_resource* scratch);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_RUST_ATTRIBUTES_HPP
