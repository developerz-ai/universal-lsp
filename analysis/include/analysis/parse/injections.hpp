// Embedded languages, found by an injections query (tree-sitter's
// injections.scm vocabulary): `@injection.content` marks the embedded text,
// `@injection.language` (or `#set! injection.language "x"`) names its language,
// `#set! injection.combined` parses every match of one language as one document. When every
// pattern has a `#set! injection.text "a|b"`, a file with none of the texts is not searched.
// `#set! injection.node "parent/child"` says the node without which a pattern matches nothing:
// see InjectionNodes.
// `#set! injection.apart`: the text is a string of the host, and what it says is a program of
// its own (`<<~RUBY` in a test), not a part of the host's as the `<script>` of a page is.
//
// An injected tree is parsed over the HOST text restricted to the content
// ranges (ts_parser_set_included_ranges), so every node it yields already
// carries host-file offsets: no mapping step exists to get wrong.
//
// One level deep: an injected region's own injections are not followed.
#ifndef ULSP_ANALYSIS_PARSE_INJECTIONS_HPP
#define ULSP_ANALYSIS_PARSE_INJECTIONS_HPP

#include "analysis/parse/query_runner.hpp"

#include <string>
#include <vector>

namespace ulsp::analysis::parse {

struct InjectionRegion {
    /// As written in the host (e.g. "py", "TypeScript"); resolve with
    /// LanguageRegistry::find_by_name, which knows the aliases.
    std::string language_name;
    /// Host byte/point ranges, sorted and non-overlapping.
    std::vector<TSRange> ranges;
    /// `injection.apart`: nothing outside means what it defines (FileFacts::quoted_at).
    bool apart = false;
};

struct InjectionScan {
    std::vector<InjectionRegion> regions;
    RunResult run;
};

InjectionScan find_injections(const CompiledQuery& injections, TSNode root, std::string_view source,
                              const RunOptions& options);

/// The nodes one of which a tree has to hold for an injections query to find anything in it:
/// `heredoc_body`, or `call_expression/template_string` for a template right below a call, which
/// is a tagged one. A text says less: most TypeScript has a backtick, and few files a tag.
/// Whoever walks the tree for something else shows each node to see(), and saves the search.
class InjectionNodes {
public:
    /// Throws ConfigError for a node that `language`, the query's, does not have.
    InjectionNodes(const CompiledQuery& injections, const TSLanguage* language);

    /// A node of the tree and the one it is a child of (null: it is the root).
    void see(TSNode node, const TSNode* parent) noexcept {
        if (seen_ || wanted_.empty()) {
            return;
        }
        const TSSymbol symbol = ts_node_symbol(node);
        for (const auto& [wanted, around] : wanted_) {
            seen_ = seen_ ||
                    (symbol == wanted &&
                     (around == 0 || (parent != nullptr && ts_node_symbol(*parent) == around)));
        }
    }

    /// Whether the query may find something in the tree whose nodes were shown, every one: always
    /// where one of its patterns says no node.
    bool may_hold() const noexcept { return seen_ || wanted_.empty(); }

private:
    struct Wanted {
        TSSymbol node = 0;
        TSSymbol parent = 0; // 0: whatever it is
    };

    std::vector<Wanted> wanted_; // none: nothing is said
    bool seen_ = false;
};

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_INJECTIONS_HPP
