// Local-variable scopes from a locals query (`@local.scope`, `@local.definition`,
// `@local.definition.*`), the data behind `#is-not? local` in tags queries: a
// name is local at a node when a definition of the same text precedes it inside
// a scope that also contains the node.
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

    struct Site {
        std::uint32_t position;
        bool file_scope;
    };

    /// The first binding in the innermost visible scope with this name.
    std::optional<Site> definition_site(TSNode node, std::string_view source,
                                        std::span<const TSNode> excluded_scopes) const;

private:
    struct Scope {
        std::uint32_t begin = 0;
        std::uint32_t end = 0;
        std::uint32_t parent = 0;
        bool file_scope = false;
    };

    struct Definition {
        std::string_view name;
        std::uint32_t position = 0;
        /// Index into scopes_ of the innermost scope containing the definition.
        std::uint32_t scope = 0;
    };

    std::uint32_t scope_at(std::uint32_t position) const;
    const Definition* first_definition(std::uint32_t scope, std::string_view name) const;

    std::vector<Scope> scopes_;
    /// Sorted by scope, name, then position.
    std::vector<Definition> definitions_;
};

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_LOCALS_HPP
