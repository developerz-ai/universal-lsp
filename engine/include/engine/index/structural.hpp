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
//
// Rules (StructuralRules) then keep only the matches that are inside / have
// / are not inside / do not have a match of another pattern.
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
        /// The bound node's bytes in the searched text (`text` is a copy of them).
        std::uint32_t start_byte = 0;
        std::uint32_t end_byte = 0;
    };

    struct Match {
        std::uint32_t start_byte = 0;
        std::uint32_t end_byte = 0;
        std::uint32_t start_line = 0; // 0-based
        std::uint32_t end_line = 0;
        /// The matched node's ancestors: tells a node from an ancestor that
        /// spans the same bytes (`foo()` and the statement that is only it).
        std::uint32_t depth = 0;
        std::vector<Binding> bindings;
    };

    /// Every match in `text` (parsed here), in document order. Stops early
    /// on `stop`; `limit` bounds the matches returned.
    std::vector<Match> find(std::string_view text, std::size_t limit,
                            const std::stop_token& stop) const;

    /// The leaf texts every match contains verbatim (the query compares each
    /// with `#eq?`), longest first. Empty for a pattern of metavariables only.
    const std::vector<std::string>& literals() const noexcept { return literals_; }

    /// False: `text` lacks one of `literals()`, so `find` would return
    /// nothing — a byte search that spares the parse. True proves nothing.
    bool may_match(std::string_view text) const noexcept;

private:
    friend class StructuralRules;
    struct Compiled;

    const analysis::parse::Language& language_;
    std::string source_;
    std::string root_type_;
    std::vector<std::string> metavariables_;
    std::vector<std::string> literals_;
    std::unique_ptr<Compiled> compiled_;
};

/// How a match relates to another pattern's match, by syntax ancestry.
enum class Relation : std::uint8_t {
    inside, // the other is a strict ancestor of the match
    has,    // the other is a strict descendant of the match
};

/// Keeps the `matches` that stand in `relation` to one of `others` (or to
/// none, when `negated`); both lists are matches in one text. O((n + m) log m).
/// Emptied when `stop` fired: a filter cut short verified nothing.
void keep_related(std::vector<StructuralPattern::Match>& matches,
                  const std::vector<StructuralPattern::Match>& others, Relation relation,
                  bool negated, const std::stop_token& stop);

/// Relational filters on a pattern's matches (ast-grep's `inside` / `has` /
/// `not`). Each is itself a pattern of the same language; "" is no rule.
/// Their metavariables are their own: `$X` in a rule does not bind the main
/// pattern's `$X`.
struct StructuralRuleSpec {
    std::string inside;     // the match lies within a match of this
    std::string has;        // a match of this lies within the match
    std::string not_inside; // no match of this encloses the match
    std::string not_has;    // no match of this lies within the match

    bool empty() const noexcept {
        return inside.empty() && has.empty() && not_inside.empty() && not_has.empty();
    }
};

class StructuralRules {
public:
    /// Throws PatternError naming the rule whose pattern is not code.
    StructuralRules(const analysis::parse::Language& language, const StructuralRuleSpec& spec);

    /// `pattern`'s matches in `text` that satisfy every rule, in document
    /// order, at most `limit`. "Within" is syntax ancestry, strict: a node is
    /// not inside itself, but it is inside an ancestor spanning the same bytes.
    /// Empty when `stop` fired: a rule that was cut short proves nothing, so
    /// no match is returned unverified. Binding text is copied only for the
    /// matches returned (nested matches bind overlapping text: copying it for
    /// every candidate is quadratic in bytes); `copied`, when given, receives
    /// the bytes of binding text copied.
    /// `text` is parsed once for the pattern and all rules, and not at all
    /// when `may_match` rules a match out.
    std::vector<StructuralPattern::Match> find(const StructuralPattern& pattern,
                                               std::string_view text, std::size_t limit,
                                               const std::stop_token& stop,
                                               std::size_t* copied = nullptr) const;

    /// `inside `…`; not has `…``: the rules as the answer shows them; "" when none.
    const std::string& describe() const noexcept { return description_; }

private:
    struct Rule {
        std::unique_ptr<StructuralPattern> pattern;
        bool within = false;  // inside (the rule's match encloses) vs has
        bool negated = false; // not
    };

    std::vector<Rule> rules_;
    std::string description_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_STRUCTURAL_HPP
