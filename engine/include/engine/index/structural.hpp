// Code-shaped search (ast-grep's idea, slice 13 `structural_search`): a code
// pattern with metavariables is parsed by the language's own grammar and
// translated into a tree-sitter query with the same shape.
//
//   $X      any one node, captured as X (two $X must match equal text)
//   $$$     any run of nodes (no capture)
//   $$$ARGS the same, named for readability (no capture)
//
// Everything else must match exactly: node types, field positions, leaf
// text. Children are anchored next to each other unless a `$$$` sits
// between them. The generated query is returned with the matches, so a
// pattern that finds nothing can be read instead of guessed at — ast-grep's
// silent-failure weakness.
#ifndef ULSP_ENGINE_INDEX_STRUCTURAL_HPP
#define ULSP_ENGINE_INDEX_STRUCTURAL_HPP

#include "analysis/parse/language_registry.hpp"
#include "engine/core/error.hpp"

#include <cstdint>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// A pattern that does not parse, or parses into no node.
class PatternError final : public core::Error {
public:
    PatternError(std::string problem, std::string fix)
        : core::Error(core::ErrorCode::config, "structural pattern", std::move(problem),
                      std::move(fix)) {}
};

class StructuralPattern {
public:
    /// Throws PatternError naming the pattern and what went wrong.
    StructuralPattern(const analysis::parse::Language& language, std::string_view pattern);
    ~StructuralPattern();
    StructuralPattern(const StructuralPattern&) = delete;
    StructuralPattern& operator=(const StructuralPattern&) = delete;
    StructuralPattern(StructuralPattern&&) = delete;
    StructuralPattern& operator=(StructuralPattern&&) = delete;

    /// The tree-sitter query the pattern became.
    const std::string& query_source() const noexcept { return source_; }

    /// The single-node metavariables (`$X`) the pattern binds, first use order.
    const std::vector<std::string>& metavariables() const noexcept { return metavariables_; }

    /// The pattern's root node type (`call_expression`, ...).
    const std::string& root_type() const noexcept { return root_type_; }

    struct Binding {
        std::string name;
        std::string text;
    };

    struct Match {
        std::uint32_t start_byte = 0;
        std::uint32_t end_byte = 0;
        std::uint32_t start_line = 0; // 0-based
        std::uint32_t end_line = 0;
        std::vector<Binding> bindings;
    };

    /// Every match in `text` (parsed here), in document order. Stops early
    /// on `stop`; `limit` bounds the matches returned.
    std::vector<Match> find(std::string_view text, std::size_t limit,
                            const std::stop_token& stop) const;

private:
    struct Compiled;

    const analysis::parse::Language& language_;
    std::string source_;
    std::string root_type_;
    std::vector<std::string> metavariables_;
    std::unique_ptr<Compiled> compiled_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_STRUCTURAL_HPP
