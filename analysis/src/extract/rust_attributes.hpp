// What the attributes of a Rust item say about whether it is built, and where a
// macro may write items nobody sees.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_RUST_ATTRIBUTES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_RUST_ATTRIBUTES_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <string_view>

namespace ulsp::analysis::extract::detail {

/// `item` may be left out of the build: an attribute written before it, or an inner
/// one at the head of its body, is `#[cfg(..)]`, a `#[cfg_attr(..)]` that can apply
/// one (anywhere in its list, nested ones too), or a `#[test]`/`#[bench]` that only
/// `cfg(test)` builds. An attribute macro is taken to keep its item.
bool rust_conditional(TSNode item, std::string_view source);

/// FileFacts::macro_blocks: each block that calls a macro where an item may stand,
/// as a statement. The standard macros that write no item (`println!`, `vec!`, ...)
/// are left out; any other may write an item of any name into the block.
void rust_macro_blocks_into(FileFacts& facts, TSNode root, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_RUST_ATTRIBUTES_HPP
