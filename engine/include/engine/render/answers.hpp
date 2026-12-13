// Answers as text and as JSON, from one function per answer shape, so the two
// can never drift. The CLI prints `text` (or wraps `data` in its --json
// envelope); the MCP tools (slice 13) reuse the same renderers. Positions are
// 1-based lines for people and agents reading paths (`src/a.ts:12`) — this is
// not the LSP wire, which converts at its own boundary.
#ifndef ULSP_ENGINE_RENDER_ANSWERS_HPP
#define ULSP_ENGINE_RENDER_ANSWERS_HPP

#include "engine/index/doc_mentions.hpp"
#include "engine/index/history.hpp"
#include "engine/index/queries.hpp"
#include "engine/rpc/json.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::render {

struct Rendered {
    /// One line: what the answer says.
    std::string summary;
    /// The full text answer, newline-terminated.
    std::string text;
};

/// Where to fill JSON: `data` is an object of `doc`.
struct JsonOut {
    rpc::MutDoc& doc;
    rpc::MutVal data;
};

/// A node as JSON: {path, kind, name, line, end_line, handle}.
rpc::MutVal node_json(rpc::MutDoc& doc, const indexer::IndexSnapshot& snap, std::uint32_t node);

Rendered search(const indexer::IndexSnapshot& snap, std::string_view query,
                const std::vector<indexer::SearchHit>& hits, JsonOut out);

/// `root` is read for signatures when the file is unchanged since indexing.
/// `history` (may be null): piped-in blame, profile and co-change lines.
Rendered symbols(const indexer::IndexSnapshot& snap, const std::filesystem::path& root,
                 std::string_view spec, const std::vector<indexer::Row>& rows, JsonOut out,
                 const indexer::History* history = nullptr);

Rendered relations(const indexer::IndexSnapshot& snap, const indexer::Relations& rel, JsonOut out);

Rendered impact(const indexer::IndexSnapshot& snap, const indexer::Impact& impact,
                std::uint32_t depth, JsonOut out);

/// Every hop with the edge it took and that edge's provenance.
Rendered path(const indexer::IndexSnapshot& snap, std::string_view from, std::string_view to,
              const indexer::PathResult& result, JsonOut out);

Rendered cycles(const std::vector<std::vector<std::string>>& cycles, JsonOut out);

/// Paths one per line (affected tests, impacted files).
Rendered path_list(std::string_view what, const std::vector<std::string>& paths, JsonOut out);

} // namespace ulsp::render

#endif // ULSP_ENGINE_RENDER_ANSWERS_HPP
