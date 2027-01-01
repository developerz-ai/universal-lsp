// Demand-driven indexing (ADR 0015): which files a query needs before it can
// answer, on a workspace that is not fully indexed yet. Pure functions over
// the workspace's paths and a snapshot; the host (workspace_host.hpp) runs them
// and integrates what they pick ahead of everything else.
//
//   seed       named paths, then files whose text defines what a query token names,
//              has it as a word, or has it at all (a bounded byte scan); a file whose
//              own name holds a token comes before those that have as much
//   neighbours the seed's imports, resolved by path or by module name,
//              transitively up to `import_depth` hops
//   priority   the rest, nearest the focus first, for the background chunks
#ifndef ULSP_ENGINE_SESSION_DEMAND_HPP
#define ULSP_ENGINE_SESSION_DEMAND_HPP

#include "engine/core/thread_pool.hpp"
#include "engine/index/index_snapshot.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::parse {
class LanguageRegistry;
}

namespace ulsp::session {

using PathSet = std::set<std::string, std::less<>>;

/// What a request is about.
struct Demand {
    /// Repo-relative paths it names (`src/a.ts`, `src/a.ts:12` — the line is dropped).
    std::vector<std::string> paths;
    /// Free text: symbol names, search words.
    std::string query;
    /// Text with the frames of a stack trace: the files those are in, and no other word of it.
    std::string trace{};
    /// It is asked in order to write. An answer may miss what no event told of, and says how fresh
    /// it is; a write would leave that broken. So the disk is asked, and not the watcher alone.
    bool everywhere = false;

    bool empty() const noexcept { return paths.empty() && query.empty() && trace.empty(); }
};

struct DemandLimits {
    /// Seed files at most (named paths always count).
    std::size_t max_files = 48;
    /// Import hops followed from the seed.
    std::uint32_t import_depth = 2;
    /// Neighbour files at most, over all hops.
    std::size_t max_neighbours = 96;
    /// Content scan: files larger than this are not read.
    std::uint64_t max_scan_file_bytes = std::uint64_t{1} << 20;
    /// Lines parsed to see whether they define a token, when more files have it as a word
    /// than there is room for.
    std::size_t max_judged_lines = 2048;
};

/// Identifier-like tokens of `query` worth matching (length >= 3), unique, in order.
std::vector<std::string> query_tokens(std::string_view query);

/// The seed files of `demand` among `live_paths` (repo-relative, sorted; the
/// host passes the pending ones — integrated files answer through the index). The
/// content scan reads files under `root` on `pool` and stops at `stop`.
PathSet select_seed(std::span<const std::string> live_paths, const std::filesystem::path& root,
                    const Demand& demand, const DemandLimits& limits,
                    const analysis::parse::LanguageRegistry& languages, core::BackgroundPool& pool,
                    const std::stop_token& stop);

/// Files that files in `from` import, resolved against `live_paths`: a relative
/// spec by path (with extension and index-file probing), any other by its last
/// segment as a file stem or a directory name. At most `max` paths, not in `from`.
PathSet import_neighbours(std::span<const std::string> live_paths,
                          const indexer::IndexSnapshot& snap, const PathSet& from, std::size_t max);

/// `pending` ordered for background integration: files sharing the longest
/// directory prefix with any of `focus` first, then by path.
std::vector<std::string> prioritize(std::span<const std::string> pending, const PathSet& focus);

/// Hands the pending files out in that order, a chunk at a time. They are ordered
/// once per focus, not once per chunk: what turns up meanwhile comes after them.
class BulkOrder {
public:
    /// Orders by this from the next chunk on.
    void focus(PathSet files);

    /// At most `n` (> 0) files of `pending`: none only when it is empty.
    PathSet next(const PathSet& pending, std::size_t n);

private:
    PathSet focus_;
    std::vector<std::string> ordered_;
    std::size_t at_ = 0; // ordered_[0, at_) was handed out
};

} // namespace ulsp::session

#endif // ULSP_ENGINE_SESSION_DEMAND_HPP
