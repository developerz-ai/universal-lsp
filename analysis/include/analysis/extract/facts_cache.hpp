// FileFacts by (content XXH3-128, extractor version): identical bytes under
// identical rules never re-extract. The extractor version
// (Language::extractor_version) folds in the engine version, grammar and
// rules, so a plugin or grammar change misses instead of serving stale facts.
//
// In-memory, LRU-bounded by entry count. Persistence across restarts is the
// engine cache's job (plan slice 12), which stores the same key.
//
// Not thread-safe: owned and used by the workspace's committer strand.
// Entries are immutable and shared with in-flight readers, the one sanctioned
// shared_ptr use (code-style, Ownership).
#ifndef ULSP_ANALYSIS_EXTRACT_FACTS_CACHE_HPP
#define ULSP_ANALYSIS_EXTRACT_FACTS_CACHE_HPP

#include "analysis/extract/file_facts.hpp"
#include "engine/core/hash.hpp"

#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <unordered_map>

namespace ulsp::analysis::extract {

struct FactsKey {
    core::Hash128 content;
    std::uint64_t extractor_version = 0;

    friend bool operator==(const FactsKey&, const FactsKey&) = default;
};

/// The key for `bytes` extracted as `language`.
FactsKey facts_key(const parse::Language& language, std::string_view bytes);

struct FactsKeyHash {
    std::size_t operator()(const FactsKey& k) const noexcept {
        return static_cast<std::size_t>(k.content.low ^ (k.content.high * 0x9E3779B97F4A7C15ULL) ^
                                        (k.extractor_version << 1U));
    }
};

class FactsCache {
public:
    /// Throws InvariantError for a zero capacity.
    explicit FactsCache(std::size_t max_entries);

    /// The cached facts, marked most recently used; nullptr on a miss.
    std::shared_ptr<const FileFacts> find(const FactsKey& key);

    /// Inserts or replaces; evicts the least recently used past capacity.
    void insert(const FactsKey& key, std::shared_ptr<const FileFacts> facts);

    std::size_t size() const noexcept { return index_.size(); }

private:
    using Entry = std::pair<FactsKey, std::shared_ptr<const FileFacts>>;

    std::size_t max_entries_;
    std::list<Entry> lru_; // front: most recent
    std::unordered_map<FactsKey, std::list<Entry>::iterator, FactsKeyHash> index_;
};

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_FACTS_CACHE_HPP
