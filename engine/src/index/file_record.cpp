#include "engine/index/file_record.hpp"

#include "engine/cache/byte_codec.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/core/error.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::indexer {

FactsSummary summarize(const analysis::extract::FileFacts& facts) {
    using analysis::extract::TestKind;
    const auto& kinds = facts.tests.kind;
    const auto has = [&](TestKind kind) { return std::ranges::find(kinds, kind) != kinds.end(); };
    return {facts.language,
            static_cast<std::uint32_t>(facts.defs.size()),
            facts.unparsed,
            facts.syntax_errors,
            has(TestKind::test) || has(TestKind::suite) || has(TestKind::titled),
            has(TestKind::named),
            analysis::resolve::sets_autoload(facts),
            has(TestKind::provider) || has(TestKind::everywhere),
            analysis::resolve::found_by_no_name(facts),
            analysis::resolve::package_key(facts.package)};
}

Extracted::Extracted(analysis::extract::FactsKey key_, analysis::extract::FileFacts facts,
                     std::vector<DefDigest> digests, std::string failure_, Beside beside)
    : key(key_), failure(std::move(failure_)), summary_(summarize(facts)),
      body_(std::make_shared<const Body>(Body{std::move(facts), std::move(digests)})) {
    auto held = std::make_shared<std::string>(beside.words);
    *held += beside.docs;
    *held += beside.prose;
    const std::string_view all(*held);
    beside_.words = all.substr(0, beside.words.size());
    beside_.docs = all.substr(beside.words.size(), beside.docs.size());
    beside_.prose = all.substr(beside.words.size() + beside.docs.size());
    keep_ = std::move(held);
    once_.call([] {}); // nothing to decode
    decoded_.store(true, std::memory_order_release);
}

Extracted::Extracted(analysis::extract::FactsKey key_, FactsSummary summary, std::string failure_,
                     Beside beside, std::string_view encoded, std::shared_ptr<const void> keep,
                     Decoder decode, SurfaceDecoder decode_surface, DecodeHealth* health)
    : key(key_), failure(std::move(failure_)), summary_(std::move(summary)), beside_(beside),
      encoded_(encoded), keep_(std::move(keep)), decode_(decode), decode_surface_(decode_surface),
      health_(health) {
    if (keep_ == nullptr || decode_ == nullptr || decode_surface_ == nullptr) {
        throw core::InvariantError("indexer::Extracted", "lazy facts without their bytes' owner",
                                   "pass the mapped segment as `keep`, or decode eagerly");
    }
}

std::string encode_docs(const std::vector<std::string>& heads) {
    if (heads.empty()) {
        return {};
    }
    cache::ByteWriter out;
    for (const auto& head : heads) {
        out.str(head);
    }
    return cache::encode_cold_block(out.take());
}

template <class F>
auto Extracted::checked(F&& decode) const {
    try {
        return decode();
    } catch (const core::Error& e) {
        if (health_ != nullptr) {
            health_->reject(e.problem());
        }
        throw cache::CacheRejected("indexer::Extracted", e.problem());
    }
}

std::vector<std::string> Extracted::doc_heads() const {
    if (beside_.docs.empty()) {
        return {};
    }
    return checked([this] {
        std::string scratch;
        cache::ByteReader in(cache::decode_cold_block(beside_.docs, scratch), "FACTS docs");
        std::vector<std::string> heads;
        for (std::uint32_t d = 0; d < summary_.defs; ++d) {
            heads.emplace_back(in.str());
        }
        in.expect_done();
        return heads;
    });
}

analysis::extract::ProseMap Extracted::prose() const {
    return checked([this] { return analysis::extract::ProseMap(beside_.prose); });
}

const Extracted::Body& Extracted::body() const {
    once_.call([this] {
        body_ = checked([this] {
            auto body = std::make_shared<const Body>(decode_(encoded_));
            check_summary(body->facts);
            return body;
        });
        decoded_.store(true, std::memory_order_release);
    });
    return *body_;
}

const analysis::extract::FileFacts& Extracted::surface() const {
    surface_once_.call([this] {
        if (decoded()) {
            surface_ = &body_->facts;
            return;
        }
        surface_body_ = checked([this] {
            auto surface = decode_surface_(encoded_);
            check_summary(*surface);
            return surface;
        });
        surface_ = surface_body_.get();
    });
    return *surface_;
}

std::shared_ptr<const analysis::extract::FileFacts> Extracted::full() const {
    if (decoded()) {
        return {body_, &body_->facts};
    }
    return checked([this] {
        auto facts = std::make_shared<const analysis::extract::FileFacts>(decode_(encoded_).facts);
        check_summary(*facts);
        return facts;
    });
}

void Extracted::check_summary(const analysis::extract::FileFacts& facts) const {
    if (summarize(facts) != summary_) {
        throw core::InvariantError("indexer::Extracted",
                                   "decoded facts disagree with their summary",
                                   "the cache entry is inconsistent: rebuild the index");
    }
}

std::string qualified_jvm_type(const analysis::extract::FileFacts& facts, std::uint32_t def) {
    if ((facts.language != "java" && facts.language != "kotlin") ||
        !analysis::extract::names_type(facts.defs.kind[def])) {
        return {};
    }
    const auto nested = facts.str(facts.defs.qualified_name[def]);
    if (nested.empty()) {
        return {};
    }
    return facts.package.empty() ? std::string(nested) : facts.package + "." + std::string(nested);
}

} // namespace ulsp::indexer
