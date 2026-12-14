// Local-variable scopes from a locals query (its captures: "`locals` captures" in
// docs/plugins/authoring.md), the data behind `#is-not? local` in tags queries:
// a name is local at a node when a definition of the same text precedes it
// inside a scope that also contains the node.
//
// Borrows the source text: the index must not outlive the buffer it was built from.
#ifndef ULSP_ANALYSIS_PARSE_LOCALS_HPP
#define ULSP_ANALYSIS_PARSE_LOCALS_HPP

#include "analysis/parse/query_runner.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::parse {

class LocalsIndex {
public:
    /// Runs `locals_query` over `root`. `result` reports a hit match limit or a
    /// cancellation, which the caller folds into its own partial/cancelled state.
    static LocalsIndex build(const CompiledQuery& locals_query, TSNode root,
                             std::string_view source, const RunOptions& options, RunResult& result);

    /// True when `node`'s text names a local definition visible at `node`.
    bool is_local(TSNode node, std::string_view source) const;

    struct Scope {
        std::uint32_t begin = 0;
        std::uint32_t end = 0;
        std::uint32_t parent = 0; // scope 0, the whole text, is its own
        bool file_scope = false;
        bool function = false; // `@local.scope.function`: has what a `@local.hoisted` in it binds
        bool member = false;   // `@local.scope.member`: sees no initializer name around it
    };

    struct Definition {
        std::string_view name;
        std::uint32_t position = 0;
        /// Index into scopes() of the scope that has it.
        std::uint32_t scope = 0;
        /// The first offset that sees it.
        std::uint32_t from = 0;
        bool deferred = false;    // `@local.after`: not seen before `from` even looking ahead
        bool initializer = false; // `@local.definition.initializer`
    };

    /// Parents before children. Scope 0 is the whole text.
    std::span<const Scope> scopes() const { return scopes_; }

    /// By scope, name, then the offset that first sees each.
    std::span<const Definition> definitions() const { return definitions_; }

    /// What `node`'s text means short of the file's own names: the last visible
    /// definition of the innermost scope that has one; null when only the file has.
    const Definition* inner_definition(TSNode node, std::string_view source) const;

    /// The innermost scope around `node`, not one that `node` opens.
    std::uint32_t scope_around(TSNode node) const;

    /// The innermost scope at `position`.
    std::uint32_t scope_at(std::uint32_t position) const;

    struct Site {
        std::uint32_t position;
        bool file_scope;
    };

    /// The first binding in the innermost visible scope with this name, or the last one seen
    /// where each is a variable of its own (`@local.after`).
    std::optional<Site> definition_site(TSNode node, std::string_view source,
                                        std::span<const TSNode> excluded_scopes) const;

private:
    std::span<const Definition> named(std::uint32_t scope, std::string_view name) const;
    /// The last definition of `name` in `scope` that `at` sees, or null. `from_member`: there
    /// is a member scope between the two.
    const Definition* visible(std::uint32_t scope, std::string_view name, std::uint32_t at,
                              bool from_member) const;

    std::vector<Scope> scopes_;
    std::vector<Definition> definitions_;
};

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_LOCALS_HPP
