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
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

struct TraceFrame {
    std::string path;       // as written: absolute, relative, or a bare file name
    std::uint32_t line = 0; // 1-based
    /// 1-based line of the trace text the frame came from.
    std::uint32_t trace_line = 0;
    /// 1-based column when the trace gives one (`a.js:12:7`); 0 otherwise.
    std::uint32_t column = 0;
    /// Recognized V8 frames count UTF-16 code units. Other frames use the line.
    bool v8_column = false;
    /// The function the trace says it is in, by the last part of its name; "" where it says none.
    std::string function{};
    /// What the trace has for it where a compiler makes that of another name: the `get_Total` of a
    /// property `Total`. "" where it makes none. A method may be called so as well.
    std::string compiled{};
    /// What the trace has before that name, with what the function is in: `Shop.Desk.`. "" where it
    /// has another thing there, as V8 the class of the object, which may have it from a base.
    std::string holder{};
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
    /// `file` matched by trailing path segments only (a trace from another
    /// checkout, a CI path): likely, not proven.
    bool suffix_only = false;
    /// The innermost definition containing the line (and the column, when
    /// the frame has one and the file is as indexed). Where the trace names another function
    /// (`named`) the one of `file` called that, the nearest to the line.
    std::optional<Row> symbol;
    enum class Named : std::uint8_t {
        there,     // at the line, or the trace says no name
        elsewhere, // the file was edited since: `symbol` is what ran, `at_line` is there now
        nowhere,   // no definition of the file is called so, `symbol` is what is at the line
    };
    Named named = Named::there;
    std::optional<Row> at_line; // of Named::elsewhere
    /// The lines the file has, where the frame's is behind the last of them; else 0.
    std::uint32_t lines = 0;
    /// The path lies under the workspace root and no indexed file is there (an
    /// ignored one, one of a language without a plugin): code of this
    /// workspace the index knows nothing of, no library.
    bool unindexed = false;
};

/// Paths are normalized first (`a/../b.ts` is `b.ts`); an absolute path under
/// `root` (canonical) is that workspace-relative path, also when only the links
/// in it lead there: the disk is asked for one that is no indexed file as it is
/// spelled, but on Windows for its case alone. Otherwise a frame resolves to the
/// indexed file sharing the most trailing segments — at least two when the
/// frame names directories (`/usr/lib/store.py` is not `store.py`), any
/// namesake for a bare file name. Stops early once `expired()`.
std::vector<ResolvedFrame> resolve_trace(const IndexSnapshot& snap,
                                         const std::filesystem::path& root,
                                         const std::vector<TraceFrame>& frames,
                                         const std::function<bool()>& expired = {});

/// Of `files`, sorted, which the index may not have as they are: those that resolve_trace() has to
/// read for the frames of `trace`. Of several that fit a frame equally well, two: it is ambiguous.
std::vector<std::string> files_of_trace(std::string_view trace, std::span<const std::string> files,
                                        const std::filesystem::path& root);

/// The innermost live definition of `file` containing 0-based `line`; with
/// `byte` (the frame's offset in the file), the innermost containing it.
std::optional<Row> enclosing_definition(const IndexSnapshot& snap, std::uint32_t file,
                                        std::uint32_t line,
                                        std::optional<std::uint32_t> byte = std::nullopt);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_TRACE_HPP
