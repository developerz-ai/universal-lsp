// The doc comment of a definition: the comment that ends on the line above it, in every
// language by one rule. A grammar says what is a comment and what is an attribute; which
// marks a language writes them with is nobody's business here (doc_text.hpp).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_DOC_COMMENTS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_DOC_COMMENTS_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <functional>
#include <optional>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// Whether a node is a comment, in any grammar.
bool is_comment(TSNode node);

/// Whether a node is an attribute, an annotation or a decorator, in any grammar.
bool is_attribute(TSNode node);

/// Where a file's text begins, a `#!` or `<?php` line aside: a comment there may be its licence.
std::size_t first_text(std::string_view source);

/// What is known of the file around a definition.
struct DocContext {
    std::size_t first_text = 0; // of the file, found once for all its definitions
    /// Whether a node is a definition: the comment above it is its own.
    std::function<bool(TSNode)> other;
    /// Of what `@doc.attribute` captured: the doc in it (Elixir's `@doc "..."`), empty when it
    /// only stands between one and its definition (`@spec`). Nullopt for any other node.
    std::function<std::optional<Span>(TSNode)> attribute;
};

/// The lines of comment that end on the line above `def`, above its attributes and what it is
/// wrapped in (`export`, `template <class T>`, a decorator), or the attribute that is its doc;
/// empty when there is neither.
///
/// No doc: what a blank line separates, a comment at the end of a line of code, a ruler
/// (`// -----`), the file's licence, commented-out code and what is said of the file (`//!`).
Span doc_above(TSNode def, std::string_view source, const DocContext& context);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_DOC_COMMENTS_HPP
