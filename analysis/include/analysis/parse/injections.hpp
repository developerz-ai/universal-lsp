// Embedded languages, found by an injections query (tree-sitter's
// injections.scm vocabulary): `@injection.content` marks the embedded text,
// `@injection.language` (or `#set! injection.language "x"`) names its language,
// `#set! injection.combined` parses every match of one language as one document. When every
// pattern has a `#set! injection.text "a|b"`, a file with none of the texts is not searched.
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

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_INJECTIONS_HPP
