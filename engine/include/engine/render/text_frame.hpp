// The frame every MCP tool answer is text inside (gold-standards
// tools-and-mcp: status, summary, next — here as plain lines, ADR 0012 keeps
// answers text). The body is the tool's own layout; `explore`'s is the
// dz-parsed one, which the frame lines around it never disturb.
//
//   status: ok
//   summary: <one line>
//   index: epoch 12 · pending 3 files
//   <blank>
//   <body>
//   <blank>
//   next: <a concrete follow-up call>
#ifndef ULSP_ENGINE_RENDER_TEXT_FRAME_HPP
#define ULSP_ENGINE_RENDER_TEXT_FRAME_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/render/budget.hpp"

#include <optional>
#include <string>
#include <vector>

namespace ulsp::render {

struct Frame {
    /// ok | partial | not_found | refused | preview | applied
    std::string status = "ok";
    std::string summary;
    /// `freshness(snapshot)`; empty: no index line (an answer not from an index).
    std::string freshness;
    std::string body;
    std::vector<std::string> next;
    /// Seconds after which a retry can see more (a deadline cut the answer short).
    std::optional<unsigned> retry_after_s;
    /// The rendered answer never exceeds this (budget.hpp `enforce_cap`).
    std::size_t cap = max_budget_chars;
};

/// `epoch N · pending K files` (+ `· not reconciled` before the first walk).
/// Counts only: a pending path listed here would read as a citation.
std::string freshness(const indexer::IndexStatus& status);

std::string render(const Frame& frame);

/// A JSON string literal of `text` (quotes, backslashes, control bytes
/// escaped): the arguments in a `next:` call.
std::string quote(std::string_view text);

} // namespace ulsp::render

#endif // ULSP_ENGINE_RENDER_TEXT_FRAME_HPP
