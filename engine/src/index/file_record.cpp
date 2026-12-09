#include "engine/index/file_record.hpp"

#include "engine/core/error.hpp"

#include <utility>

namespace ulsp::indexer {

FactsSummary summarize(const analysis::extract::FileFacts& facts) {
    return {facts.language, static_cast<std::uint32_t>(facts.defs.size()), facts.unparsed,
            facts.syntax_errors};
}

Extracted::Extracted(analysis::extract::FactsKey key_, analysis::extract::FileFacts facts,
                     std::vector<DefDigest> digests, std::string failure_)
    : key(key_), failure(std::move(failure_)), summary_(summarize(facts)),
      body_{std::move(facts), std::move(digests)} {
    std::call_once(once_, [] {}); // nothing to decode
    decoded_.store(true, std::memory_order_release);
}

Extracted::Extracted(analysis::extract::FactsKey key_, FactsSummary summary, std::string failure_,
                     std::string_view encoded, std::shared_ptr<const void> keep, Decoder decode)
    : key(key_), failure(std::move(failure_)), summary_(std::move(summary)), encoded_(encoded),
      keep_(std::move(keep)), decode_(decode) {
    if (keep_ == nullptr || decode_ == nullptr) {
        throw core::InvariantError("indexer::Extracted", "lazy facts without their bytes' owner",
                                   "pass the mapped segment as `keep`, or decode eagerly");
    }
}

const Extracted::Body& Extracted::body() const {
    std::call_once(once_, [this] {
        body_ = decode_(encoded_);
        if (summarize(body_.facts) != summary_) {
            throw core::InvariantError("indexer::Extracted",
                                       "decoded facts disagree with their summary",
                                       "the cache entry is inconsistent: rebuild the index");
        }
        decoded_.store(true, std::memory_order_release);
    });
    return body_;
}

} // namespace ulsp::indexer
