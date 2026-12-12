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
      body_(std::make_shared<const Body>(Body{std::move(facts), std::move(digests)})) {
    std::call_once(once_, [] {}); // nothing to decode
    decoded_.store(true, std::memory_order_release);
}

Extracted::Extracted(analysis::extract::FactsKey key_, FactsSummary summary, std::string failure_,
                     std::string_view encoded, std::shared_ptr<const void> keep, Decoder decode,
                     SurfaceDecoder decode_surface)
    : key(key_), failure(std::move(failure_)), summary_(std::move(summary)), encoded_(encoded),
      keep_(std::move(keep)), decode_(decode), decode_surface_(decode_surface) {
    if (keep_ == nullptr || decode_ == nullptr || decode_surface_ == nullptr) {
        throw core::InvariantError("indexer::Extracted", "lazy facts without their bytes' owner",
                                   "pass the mapped segment as `keep`, or decode eagerly");
    }
}

const Extracted::Body& Extracted::body() const {
    std::call_once(once_, [this] {
        auto body = std::make_shared<const Body>(decode_(encoded_));
        check_summary(body->facts);
        body_ = std::move(body);
        decoded_.store(true, std::memory_order_release);
    });
    return *body_;
}

const analysis::extract::FileFacts& Extracted::surface() const {
    std::call_once(surface_once_, [this] {
        if (decoded()) {
            surface_ = &body_->facts;
            return;
        }
        auto surface =
            std::make_unique<const analysis::extract::FileFacts>(decode_surface_(encoded_));
        check_summary(*surface);
        surface_body_ = std::move(surface);
        surface_ = surface_body_.get();
    });
    return *surface_;
}

std::shared_ptr<const analysis::extract::FileFacts> Extracted::full() const {
    if (decoded()) {
        return {body_, &body_->facts};
    }
    auto facts = std::make_shared<const analysis::extract::FileFacts>(decode_(encoded_).facts);
    check_summary(*facts);
    return facts;
}

void Extracted::check_summary(const analysis::extract::FileFacts& facts) const {
    if (summarize(facts) != summary_) {
        throw core::InvariantError("indexer::Extracted",
                                   "decoded facts disagree with their summary",
                                   "the cache entry is inconsistent: rebuild the index");
    }
}

std::string qualified_jvm_type(const analysis::extract::FileFacts& facts, std::uint32_t def) {
    using analysis::extract::DefKind;
    const auto kind = facts.defs.kind[def];
    if ((facts.language != "java" && facts.language != "kotlin") ||
        (kind != DefKind::class_ && kind != DefKind::interface && kind != DefKind::type)) {
        return {};
    }
    const auto nested = facts.str(facts.defs.qualified_name[def]);
    if (nested.empty()) {
        return {};
    }
    return facts.package.empty() ? std::string(nested) : facts.package + "." + std::string(nested);
}

} // namespace ulsp::indexer
