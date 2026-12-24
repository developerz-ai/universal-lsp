// What a Rust path uses: `Color::Red` the value `Red` and the type `Color`. Read from
// each path's node: a query that waits for the name of a path keeps a state for each of
// the paths it is the start of, and a path of 65 000 segments took minutes.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_RUST_PATH_REFS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_RUST_PATH_REFS_HPP

#include "analysis/extract/vocabulary.hpp"

#include <tree_sitter/api.h>

#include <functional>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// The uses of `path`, a `scoped_identifier`: its last name where an expression or a
/// pattern stands, a capital before it as the type it is. What names a macro, an
/// attribute or an import is none here.
void rust_path_refs(TSNode path, std::string_view source,
                    const std::function<void(RefContext, TSNode)>& use);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_RUST_PATH_REFS_HPP
