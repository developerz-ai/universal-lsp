// Swift: what a call writes before its arguments, which is part of the name of what it calls.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_SWIFT_LABELS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_SWIFT_LABELS_HPP

#include "analysis/extract/file_facts.hpp"
#include "interner.hpp"

#include <tree_sitter/api.h>

#include <string_view>

namespace ulsp::analysis::extract::detail {

/// The row of CppFacts::argument_type for the last reference of `facts`, the call named `name`:
/// `(url,_){_{failed` of `open(url: 1, 2) { } failed: { }`, `=(url,_)` of `open(url:_:)`, which
/// names the method and calls nothing, and `?(_)` of `Till.open(till)`, which calls none either
/// where `open` is a method of a till. None where the syntax does not say.
void add_labels(FileFacts& facts, Interner& intern, TSNode name, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_SWIFT_LABELS_HPP
