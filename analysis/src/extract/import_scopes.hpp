// Where an import's names are visible, and what the module calls them
// (Imports::visible, Imports::exported_names).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_IMPORT_SCOPES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_IMPORT_SCOPES_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <optional>
#include <string_view>
#include <unordered_map>

namespace ulsp::analysis::extract::detail {

/// JavaScript, TypeScript, and the pages that hold either.
bool holds_scripts(std::string_view language);

/// Python's `global` and `nonlocal` names of each function or class body, read
/// once per body however many imports ask (one file's; `source` is its text).
class PythonDeclarations {
public:
    explicit PythonDeclarations(std::string_view source) : source_(source) {}

    /// `global_statement` or `nonlocal_statement`: how `body` declares `name`,
    /// nested functions and classes left out; empty when it does not.
    std::string_view declared(TSNode body, std::string_view name);

    /// What a value given to `name` says of the module: kGivenValue, kGivenLater, or "" where the
    /// name is a function's or a class's own. `inside`: it stands in the body of one, else that is
    /// looked for.
    std::string_view given(TSNode name, bool inside);

private:
    using Names = std::unordered_map<std::string_view, std::string_view>;

    void read(TSNode body, Names& out) const;

    std::string_view source_;
    std::unordered_map<const void*, Names> by_body_;
    std::optional<bool> any_; // whether the file says `global` at all
};

/// The block, function body or class where `name`, bound by `statement`, stays;
/// empty for the whole file, `end` kNone for the rest of it. `name` matters to
/// Python alone (`global`, `nonlocal`); empty, it is the statement's own scope.
Span visible_span(TSNode statement, std::string_view language, PythonDeclarations& python,
                  std::string_view name);

/// What the module calls the name bound at `name`; empty when nothing here says.
std::string_view exported_name(TSNode name, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_IMPORT_SCOPES_HPP
