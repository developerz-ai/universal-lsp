// The parse/extract half of the pipeline: one changed file in, its
// `Extracted` (or config text) out. Runs on the background pool; touches no
// shared mutable state — reuse lookups go through `FactsLookup`, which reads
// only maps frozen for the duration of the batch.
#ifndef ULSP_ENGINE_INDEX_EXTRACT_JOB_HPP
#define ULSP_ENGINE_INDEX_EXTRACT_JOB_HPP

#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/time_limit.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/index/file_record.hpp"
#include "engine/index/recent_trees.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace ulsp::indexer {

/// Thread-safe: called from pool workers concurrently.
using FactsLookup =
    std::function<std::shared_ptr<const Extracted>(const analysis::extract::FactsKey&)>;

/// Test seam: runs in the job before a file is parsed; what it throws is a
/// failure of that one file. Empty in production.
using ExtractFault = std::function<void(const std::string& path)>;

/// How many files of a batch are done, out of how many: called after each, from the
/// pool worker that did it.
using ExtractProgress = std::function<void(std::size_t done, std::size_t known)>;

/// Given the facts of each file that was parsed, of so many bytes, as soon as they are there:
/// from the pool worker that did it. What it throws fails the batch.
using ExtractSink =
    std::function<void(const std::shared_ptr<const Extracted>& facts, std::uint64_t source)>;

struct ExtractRequest {
    std::string path;
    core::Hash128 content;  // from the file table
    std::uint64_t size = 0; // scheduling cost
    bool node_only = false; // minified: a file node, never parsed
    std::string language;   // config override, "" for detection
    std::stop_token stop;   // the file's generation ticket
    /// The file is already indexed: this is an edit, so its tree is worth
    /// retaining for the next one (RecentTrees).
    bool edit = false;
    /// Processor time the file may take; past it, it is a failed file.
    std::chrono::milliseconds max_time = analysis::parse::kMaxFileTime;
    /// The language of the files it is included from (IncludedFiles), for one whose name and
    /// text say none; "": in none.
    std::string included;
    bool require_revision = false; // content and size came from the workspace table
};

struct ExtractOutcome {
    enum class Kind : std::uint8_t {
        source, // `record` holds extracted facts
        config, // `record` holds config text
        no_language,
        vanished,  // source unavailable; reconcile to distinguish absence from I/O
        cancelled, // superseded; the file stays pending
        unstable,  // the workspace must observe the source again before extraction
    };

    Kind kind = Kind::no_language;
    std::shared_ptr<FileRecord> record;
    /// The facts came from a lookup, not a parse.
    bool reused = false;
    /// Why a read or an override failed (logged; the file is skipped), or
    /// why extraction failed (logged; the record carries it as `failure`).
    std::string problem;
    /// Without a record: the hash of the bytes that decided it, all zero when
    /// the file could not be read. With one, `record->content` says it.
    core::Hash128 read{};
};

struct ExtractCounters {
    std::atomic<std::uint64_t> parsed{0};
    std::atomic<std::uint64_t> reused{0};
    /// Files whose extraction threw: each became a failed file node.
    std::atomic<std::uint64_t> failed{0};
    /// Parses that reused a retained tree (RecentTrees).
    std::atomic<std::uint64_t> incremental{0};
};

/// Runs every request on `pool` and blocks until all finished; results are
/// index-aligned with `requests`. The caller must not be a worker of `pool`.
///
/// One file never fails the batch: an error while parsing or extracting it
/// (our bug or its bytes) is caught here, at the job seam, and the file
/// becomes a `source` outcome whose record carries `failure`. Only
/// cancellation and out-of-memory escape a job.
///
/// `trees` (may be null) parses an `edit` request against its file's
/// previous tree and retains the new one.
std::vector<ExtractOutcome>
run_extract_jobs(const std::filesystem::path& root, std::span<const ExtractRequest> requests,
                 const analysis::parse::LanguageRegistry& registry, const FactsLookup& lookup,
                 core::BackgroundPool& pool, ExtractCounters& counters, RecentTrees* trees,
                 const ExtractFault& fault = {}, const ExtractProgress& progress = {},
                 const ExtractSink& parsed = {});

/// The language of `path`, for the index and an open document alike: the
/// `ulsp.toml` override when given, else detection by name, then by `text`
/// (the whole file; unused unless `registry.reads_text(path)`). nullptr: none.
/// Throws ConfigError for an override naming no language.
const analysis::parse::Language* detect_language(const analysis::parse::LanguageRegistry& registry,
                                                 const std::string& path,
                                                 const std::string& override_id,
                                                 std::string_view text);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_EXTRACT_JOB_HPP
