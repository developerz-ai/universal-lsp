// Facts segments: the extracted FileFacts of a checkpoint, in immutable
// append-only files beside index.ulix. Facts are content-addressed (FactsKey),
// so a checkpoint writes only the facts no earlier segment holds — one edit,
// one small segment — and index.ulix names the segments it uses. Past half
// dead (keys no record uses any more) the live facts are rewritten into one
// segment and the old ones go with the next cleanup.
//
//   facts-<seq>.ulf   a ulix container: one section, the encoded entries
#ifndef ULSP_ENGINE_CACHE_FACTS_STORE_HPP
#define ULSP_ENGINE_CACHE_FACTS_STORE_HPP

#include "engine/cache/ulix.hpp"
#include "engine/core/file_identity.hpp"
#include "engine/index/extract_job.hpp"
#include "engine/index/file_record.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ulsp::cache {

using FactsMap =
    std::unordered_map<analysis::extract::FactsKey, std::shared_ptr<const indexer::Extracted>,
                       analysis::extract::FactsKeyHash>;

struct FactsSegment {
    /// File name in the cache directory: facts-<seq>.ulf.
    std::string file;
    std::vector<analysis::extract::FactsKey> keys;
    std::uint64_t bytes = 0;
    /// As of a pack (PackFile::identity): the very file, not stored.
    std::optional<core::FileIdentity> identity{};

    friend bool operator==(const FactsSegment&, const FactsSegment&) = default;
};

struct FactsWrite {
    /// What the new checkpoint names.
    std::vector<FactsSegment> segments;
    /// Bytes written this time (0: every fact was already stored).
    std::uint64_t written = 0;
    bool compacted = false;
};

/// facts-<seq>.ulf, and no path.
bool is_segment_name(std::string_view name) noexcept;

/// A segment file's bytes, and the keys of its entries in their order.
struct EncodedSegment {
    std::vector<analysis::extract::FactsKey> keys;
    std::string bytes;
};

EncodedSegment encode_segment(std::span<const indexer::Extracted* const> facts);

/// Writes `encoded` as facts-<sequence>.ulf (atomic write, `fault` as in write_atomic).
/// Caller holds the writer lock.
FactsSegment store_segment(const std::filesystem::path& dir, std::uint64_t sequence,
                           EncodedSegment encoded, const FaultHook& fault = {});

using EachEntry = std::function<void(std::shared_ptr<const indexer::Extracted>)>;

/// Gives `each` the entries of one segment, in their order. Throws CacheRejected for one
/// that is missing or corrupt. `health`: as in read_facts. Returns the file's size.
std::uint64_t read_segment(const std::filesystem::path& dir, const std::string& file,
                           const std::shared_ptr<indexer::DecodeHealth>& health,
                           const EachEntry& each);

/// Stores the facts of `records` that neither a listed segment still on disk
/// nor `base` holds, in a new segment `facts-<sequence>.ulf` (atomic write).
/// `fault("facts")` is called first. Caller holds the writer lock.
FactsWrite write_facts(const std::filesystem::path& dir, std::uint64_t sequence,
                       const std::vector<indexer::RecordPtr>& records,
                       std::vector<FactsSegment> previous, const indexer::FactsLookup& base,
                       const FaultHook& fault);

/// Decodes every listed segment into `out`. Throws CacheRejected for a
/// missing, corrupt or mislabelled segment; an entry whose body turns out
/// undecodable at its first use tells `health` (may be null). Returns the bytes read.
std::uint64_t read_facts(const std::filesystem::path& dir,
                         const std::vector<FactsSegment>& segments, FactsMap& out,
                         const std::shared_ptr<indexer::DecodeHealth>& health = {});

/// The FACTS section of index.ulix: the segment list.
std::string encode_segments(const std::vector<FactsSegment>& segments);
std::vector<FactsSegment> decode_segments(std::string_view bytes);

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_FACTS_STORE_HPP
