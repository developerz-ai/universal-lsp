// Reads that are writes, and the other way round, by the type of what is read: Swift's
// `lines.append(l)` changes the array a property holds, `cache["a"] = 1` runs a setter on an
// object.
#ifndef ULSP_ANALYSIS_SRC_TYPES_VALUE_WRITES_HPP
#define ULSP_ANALYSIS_SRC_TYPES_VALUE_WRITES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/types/infer.hpp"

#include <tree_sitter/api.h>

#include <string_view>

namespace ulsp::analysis::types {

/// Sets Refs::context of them. `root` and `source` are the tree and text that `types` and `facts`
/// were made from; Refs::receiver_type is filled.
void value_writes(const FileTypes& types, extract::FileFacts& facts, TSNode root,
                  std::string_view source);

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_SRC_TYPES_VALUE_WRITES_HPP
