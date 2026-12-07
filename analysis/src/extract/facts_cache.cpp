#include "analysis/extract/facts_cache.hpp"

#include "engine/core/error.hpp"

#include <utility>

namespace ulsp::analysis::extract {

FactsKey facts_key(const parse::Language& language, std::string_view bytes) {
    return {core::hash128(bytes), language.extractor_version()};
}

FactsCache::FactsCache(std::size_t max_entries) : max_entries_(max_entries) {
    if (max_entries == 0) {
        throw core::InvariantError(
            "extract::FactsCache", "capacity 0",
            "size the cache from config; a cache that holds nothing is a bug");
    }
}

std::shared_ptr<const FileFacts> FactsCache::find(const FactsKey& key) {
    const auto it = index_.find(key);
    if (it == index_.end()) {
        return nullptr;
    }
    lru_.splice(lru_.begin(), lru_, it->second);
    return it->second->second;
}

void FactsCache::insert(const FactsKey& key, std::shared_ptr<const FileFacts> facts) {
    if (facts == nullptr) {
        throw core::InvariantError("extract::FactsCache::insert", "null facts",
                                   "cache the extracted FileFacts, never an absent result");
    }
    if (const auto it = index_.find(key); it != index_.end()) {
        it->second->second = std::move(facts);
        lru_.splice(lru_.begin(), lru_, it->second);
        return;
    }
    lru_.emplace_front(key, std::move(facts));
    index_.emplace(key, lru_.begin());
    if (index_.size() > max_entries_) {
        index_.erase(lru_.back().first);
        lru_.pop_back();
    }
}

} // namespace ulsp::analysis::extract
