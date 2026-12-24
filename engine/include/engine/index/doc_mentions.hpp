// Docs in the graph's answers (plan 101 slice 21, F15): Markdown sections are
// already `section` nodes; this links their inline code spans to the
// definitions they name — "which docs mention X" — and reports spans shaped
// like a code reference that name nothing any more ("docs drift").
//
// A span names a definition when, with a trailing `()` / `(args)` dropped,
// it equals the definition's name or qualified name, or ends with
// `.`/`::`/`#` + its qualified name. Extraction collects the spans
// (FileFacts::code_spans), so an answer reads no Markdown.
#ifndef ULSP_ENGINE_INDEX_DOC_MENTIONS_HPP
#define ULSP_ENGINE_INDEX_DOC_MENTIONS_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

struct DocMention {
    std::string path;
    std::uint32_t line = 0;
    std::string section;
};

struct DocMentions {
    std::vector<std::vector<DocMention>> rows; // one list per row asked for, in that order
    /// false when `expired` stopped the scan while a row could still gain one.
    bool complete = true;
};

/// The spans that name each of `rows`, in file then text order, at most `limit`
/// per row: one pass over the spans the index holds, for every row (the
/// overloads of a name). `expired` (an MCP deadline) is checked before each
/// Markdown file; an answer it cut short says it is partial.
DocMentions doc_mentions(const IndexSnapshot& snap, std::span<const analysis::index::Row> rows,
                         std::size_t limit, const std::function<bool()>& expired = {});

/// `prefix` + `docs: README.md:12 (## Setup), ...` and a newline; "" when none.
std::string describe_mentions(const std::vector<DocMention>& mentions, std::string_view prefix);

struct DocDrift {
    std::string path;
    std::uint32_t line = 0;
    std::string span;
};

struct DocDrifts {
    std::vector<DocDrift> found; // sorted by path and line
    /// false when `expired` stopped the pass before every Markdown file.
    bool complete = true;
};

/// Spans shaped like a reference into this code — a qualified `A.b`, `A::b`
/// or `A#b?()` whose first part is a defined name — that name no definition.
/// (A bare `printf()` may be a library's: never reported. Nor is what reads as a
/// file's name, `README.md`, whether or not there is such a file.)
DocDrifts doc_drift(const IndexSnapshot& snap, const std::function<bool()>& expired = {});

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_DOC_MENTIONS_HPP
