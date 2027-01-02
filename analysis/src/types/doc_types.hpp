// Types written in a doc comment, as JSDoc spells them: `/** @type {Repo} */`,
// `@param {Repo} repo`, `@returns {Repo}`. Text only: what a name means is the
// generator's to say (Generator::documented).
#ifndef ULSP_ANALYSIS_SRC_TYPES_DOC_TYPES_HPP
#define ULSP_ANALYSIS_SRC_TYPES_DOC_TYPES_HPP

#include <tree_sitter/api.h>

#include <string_view>

namespace ulsp::analysis::types::detail {

/// The `/** ... */` of `n`, a node of `source`: right above its line, or before it on the
/// line, with nothing but a declaration's own words between (`export const f = `). Empty
/// without one.
std::string_view doc_comment(std::string_view source, TSNode n);

/// `T` of the comment's `@tag {T}`; with `name`, of its `@tag {T} name`. Empty without.
std::string_view doc_type(std::string_view comment, std::string_view tag, std::string_view name);

/// `Repo` or `shop.Repo` of `Repo`, `!Repo`, `?Repo`, `Repo=`, `Repo|null`. Empty for any
/// other spelling: what it says is not read.
struct DocName {
    std::string_view name;
    bool nullable = false; // `?`, `=`, or null or undefined beside it
    bool promised = false; // `Promise<Repo>`
};

DocName doc_name(std::string_view type);

} // namespace ulsp::analysis::types::detail

#endif // ULSP_ANALYSIS_SRC_TYPES_DOC_TYPES_HPP
