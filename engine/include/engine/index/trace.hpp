// Stack trace → symbols (plan 101 slice 21, F7): paste a crash, get the
// enclosing definition of every frame that points into the workspace, plus
// its callers. Parsing is pure text; resolution reads one snapshot.
//
// Frame shapes read (one frame per line, first match wins):
//   Python   File "pkg/store.py", line 12, in get
//   Java     at com.x.Store.get(Store.java:12)
//   generic  <path>:<line>[:<col>] anywhere on the line — Node/V8, Go, Rust,
//            gdb/ASan (`#3 0x… in f src/a.cc:12:3`), compilers, pytest
#ifndef ULSP_ENGINE_INDEX_TRACE_HPP
#define ULSP_ENGINE_INDEX_TRACE_HPP

#include "engine/index/queries.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

struct TraceFrame {
    std::string path;       // as written: absolute, relative, or a bare file name
    std::uint32_t line = 0; // 1-based
    /// 1-based line of the trace text the frame came from.
    std::uint32_t trace_line = 0;
};

/// Every frame of `text`, in order. Lines without a frame are skipped;
/// `\r\n` and a missing final newline are fine.
std::vector<TraceFrame> parse_trace(std::string_view text);

struct ResolvedFrame {
    TraceFrame frame;
    /// The indexed file the path names (the longest path-suffix match);
    /// nullopt: not in the workspace (a library, the runtime).
    std::optional<std::uint32_t> file;
    /// Another indexed file matched as well as `file` did (a bare name).
    bool ambiguous = false;
    /// The innermost definition containing the line.
    std::optional<Row> symbol;
};

/// A frame whose path has directories resolves only to a file whose path it
/// ends with, or that ends with it; an exact workspace-relative path wins
/// over longer namesakes. Stops early once `expired()` (fewer frames come back).
std::vector<ResolvedFrame> resolve_trace(const IndexSnapshot& snap,
                                         const std::vector<TraceFrame>& frames,
                                         const std::function<bool()>& expired = {});

/// The innermost live definition of `file` containing 0-based `line`.
std::optional<Row> enclosing_definition(const IndexSnapshot& snap, std::uint32_t file,
                                        std::uint32_t line);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_TRACE_HPP
