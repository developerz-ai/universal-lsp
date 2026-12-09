// Docs in the graph's answers (plan 101 slice 21, F15): Markdown sections are
// already `doc_section` nodes; this links their inline code spans to the
// definitions they name — "which docs mention X" — and reports spans shaped
// like a code reference that name nothing any more ("docs drift").
//
// A span names a definition when, with a trailing `()` / `(args)` dropped,
// it equals the definition's name or qualified name, or ends with
// `.`/`::`/`#` + its qualified name. Fenced and indented code blocks are
// code, not prose: their contents are not spans.
#ifndef ULSP_ENGINE_INDEX_DOC_MENTIONS_HPP
#define ULSP_ENGINE_INDEX_DOC_MENTIONS_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

struct CodeSpan {
    std::uint32_t line = 0; // 1-based
    std::string text;       // without the backticks, trimmed
    std::string section;    // the nearest heading above, "" before the first
};

/// Every inline code span of a Markdown text, in order. Pure.
std::vector<CodeSpan> code_spans(std::string_view markdown);

struct DocMention {
    std::string path;
    std::uint32_t line = 0;
    std::string section;
};

/// The code spans of every indexed Markdown file, read once per answer.
struct DocSpans {
    std::vector<std::pair<std::string, std::vector<CodeSpan>>> files;
    /// false when `expired` stopped the scan before every Markdown file.
    bool complete = true;
};

/// Reads every indexed Markdown file, checking `expired` before each one (an
/// MCP deadline): an answer built from an incomplete scan says it is partial.
DocSpans load_doc_spans(const IndexSnapshot& snap, const std::filesystem::path& root,
                        const std::function<bool()>& expired = {});

/// Spans of `docs` that name `row`, at most `limit` (stops there).
std::vector<DocMention> doc_mentions(const DocSpans& docs, const IndexSnapshot& snap,
                                     analysis::index::Row row, std::size_t limit);

/// `prefix` + `docs: README.md:12 (## Setup), ...` and a newline; "" when none.
std::string describe_mentions(const std::vector<DocMention>& mentions, std::string_view prefix);

struct DocDrift {
    std::string path;
    std::uint32_t line = 0;
    std::string span;
};

/// Spans shaped like a reference into this code — a qualified `A.b`, `A::b`
/// or `A#b()` whose first part is a defined name — that name no definition.
/// (A bare `printf()` may be a library's: never reported.) Sorted by path and line.
std::vector<DocDrift> doc_drift(const DocSpans& docs, const IndexSnapshot& snap);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_DOC_MENTIONS_HPP
