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
#include <span>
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

/// What a scan handed to tree-sitter: the cost the tests pin.
struct DocScan {
    std::size_t files = 0;  // Markdown files given to the block grammar
    std::size_t blocks = 0; // blocks of prose given to the inline grammar
};

/// Every code span of every indexed Markdown file: for an answer about all of
/// them (drift). "Which docs name X" is `doc_mentions`, which parses far less.
struct DocSpans {
    std::vector<std::pair<std::string, std::vector<CodeSpan>>> files;
    DocScan scan;
    /// false when `expired` stopped the scan before every Markdown file.
    bool complete = true;
};

/// Reads every indexed Markdown file, checking `expired` before each one (an
/// MCP deadline): an answer built from an incomplete scan says it is partial.
DocSpans load_doc_spans(const IndexSnapshot& snap, const std::filesystem::path& root,
                        const std::function<bool()>& expired = {});

struct DocMentions {
    std::vector<std::vector<DocMention>> rows; // one list per row asked for, in that order
    DocScan scan;
    /// false when `expired` stopped the scan while a row could still gain one.
    bool complete = true;
};

/// The spans that name each of `rows`, in file then text order, at most `limit`
/// per row. One pass for every row (the overloads of a name): it stops when all
/// have `limit`, and parses only the files and blocks whose text holds the name.
/// `expired` is checked before each Markdown file.
DocMentions doc_mentions(const IndexSnapshot& snap, const std::filesystem::path& root,
                         std::span<const analysis::index::Row> rows, std::size_t limit,
                         const std::function<bool()>& expired = {});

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
