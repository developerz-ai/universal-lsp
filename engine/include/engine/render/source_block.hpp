// Read-equivalent source: verbatim lines, numbered `<n>\t<text>` the way a
// file Read shows them, so the agent needs no follow-up Read. Source is
// re-read from disk on every answer and checked against the indexed content
// hash: a file that drifted since indexing has line numbers the index no
// longer vouches for, so it is served whole or not at all — never sliced at
// stale positions.
#ifndef ULSP_ENGINE_RENDER_SOURCE_BLOCK_HPP
#define ULSP_ENGINE_RENDER_SOURCE_BLOCK_HPP

#include "engine/index/file_record.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::render {

class SourceFile {
public:
    enum class State : std::uint8_t {
        fresh,    // the bytes the index saw
        drifted,  // changed on disk since indexing
        outgrown, // so, and larger than any file of an index: not read, it may be of any size
        missing,  // unreadable or gone
    };

    /// Reads `root / record.path` and compares it with `record.content`.
    static SourceFile read(const std::filesystem::path& root, const indexer::FileRecord& record);

    /// Text already in memory (an edit preview), treated as fresh.
    static SourceFile from_text(std::string text);

    State state() const noexcept { return state_; }

    const std::string& text() const noexcept { return text_; }

    std::uint32_t line_count() const noexcept {
        return static_cast<std::uint32_t>(line_starts_.size());
    }

    /// 1-based; without its line break (`\n`, and a `\r` before it).
    std::string_view line(std::uint32_t number) const;

    /// Byte offset where 1-based line `number` starts (text size past the end).
    std::uint32_t line_start(std::uint32_t number) const;

private:
    void index_lines();

    State state_ = State::missing;
    std::string text_;
    std::vector<std::uint32_t> line_starts_;
};

/// The signature of definition `def` of `record` on one line, cut at 200 bytes;
/// nullopt when it has none or `file` no longer holds the indexed bytes.
std::optional<std::string> signature(const SourceFile& file, const indexer::FileRecord& record,
                                     std::size_t def);

/// A 1-based inclusive line range.
struct LineRun {
    std::uint32_t first = 0;
    std::uint32_t last = 0;
};

/// Sorted, with runs that overlap or lie at most `join_gap` lines apart
/// merged (a one-line hole is cheaper shown than marked).
std::vector<LineRun> merge_runs(std::vector<LineRun> runs, std::uint32_t join_gap = 1);

/// Lines `first` to `last` as a block shows them, `<n>\t<text>` each.
std::string numbered(const SourceFile& file, std::uint32_t first, std::uint32_t last);

/// A fenced block: "```lang", the runs' lines as `<n>\t<text>`, a
/// `... (gap) ...` line between runs, "```". When `max_chars` would be passed
/// the block ends early with a `... (truncated: lines A-B not shown) ...`
/// line, and `truncated` is set.
std::string fenced(const SourceFile& file, const std::vector<LineRun>& runs, std::string_view lang,
                   std::size_t max_chars, bool& truncated);

} // namespace ulsp::render

#endif // ULSP_ENGINE_RENDER_SOURCE_BLOCK_HPP
