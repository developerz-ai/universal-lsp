// Facts on disk before the checkpoint that will name them.
//
// A checkpoint is written when an index is done, so a process killed in its first minutes
// (a harness's time limit, a closed terminal) would leave nothing of them, and the next one
// would be killed at the same place. Nearly all of that time goes into extraction, and what
// it makes is content-addressed: a file's facts are right wherever its bytes are met again.
// So a long batch stores its facts as it goes, in segments like any other
// (engine/cache/facts_store.hpp) that no index names yet:
//
//   - a checkpoint that comes to be names them and writes none of those facts again: the
//     same bytes, written earlier;
//   - without one, the next index reads them (`read_part`) and extracts what is left.
//
// The file's record goes on with the facts on disk, as after a warm start, and the ones in the
// heap are let go: of 23,000 files they took 480 MB by the end of the extraction.
//
// Nothing vouches for such a segment but itself, so it is used whole or not at all: its
// checksums are right and every entry decodes. A torn write has another name (AtomicWriter).
// What is never used goes with the next checkpoint's cleanup.
#ifndef ULSP_ENGINE_CACHE_FACTS_PARTS_HPP
#define ULSP_ENGINE_CACHE_FACTS_PARTS_HPP

#include "engine/cache/facts_store.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

namespace ulsp::cache {

/// Stores the facts of one batch while its jobs run.
class FactsParts {
public:
    /// A part is written once this many files, or this much source that was parsed, wait for
    /// one: about what a kill loses, a few seconds of a busy machine.
    static constexpr std::size_t part_files = 512;
    static constexpr std::uint64_t part_bytes = std::uint64_t{4} << 20;

    using Problem = std::function<void(const std::string&)>;

    /// `fault` is called before each step: part, write, write-half, fsync, rename. A part the
    /// disk refuses is told to `problem`, once, and is the last: the checkpoint writes those
    /// facts, or says why it cannot. `health`: told of an entry that does not decode later.
    FactsParts(std::filesystem::path dir, FaultHook fault, Problem problem,
               std::shared_ptr<indexer::DecodeHealth> health)
        : dir_(std::move(dir)), fault_(std::move(fault)), problem_(std::move(problem)),
          health_(std::move(health)) {}

    /// The facts of `record`, a file of `source` bytes. Thread-safe; the caller whose file fills
    /// a part writes it, while the others go on. Nobody else reads `record` until finish() is
    /// done: its facts are replaced by the stored ones.
    void add(std::shared_ptr<indexer::FileRecord> record, std::uint64_t source);

    /// Writes what waits, and gives every segment written. Once every `add` has returned.
    std::vector<FactsSegment> finish();

private:
    using Batch = std::vector<std::shared_ptr<indexer::FileRecord>>;

    void write(const Batch& records);

    std::filesystem::path dir_;
    FaultHook fault_;
    Problem problem_;
    std::shared_ptr<indexer::DecodeHealth> health_;
    std::mutex mutex_;
    /// Two files of the same bytes have the same facts.
    std::unordered_set<analysis::extract::FactsKey, analysis::extract::FactsKeyHash> seen_;
    Batch waiting_;
    std::uint64_t waiting_bytes_ = 0;
    bool refused_ = false;
    std::vector<FactsSegment> written_;
};

/// The facts segments in `dir` that are not among `named`, by name.
std::vector<std::string> unnamed_segments(const std::filesystem::path& dir,
                                          std::span<const FactsSegment> named);

struct FactsPart {
    FactsSegment segment;
    std::vector<std::shared_ptr<const indexer::Extracted>> facts;
};

/// One segment no index names, each entry decoded once to see that it can be. Throws
/// CacheRejected when it is not whole.
FactsPart read_part(const std::filesystem::path& dir, const std::string& file);

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_FACTS_PARTS_HPP
