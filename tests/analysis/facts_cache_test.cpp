#include "analysis/extract/facts_cache.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <memory>

namespace {

using namespace ulsp::analysis;
using extract::FactsCache;
using extract::FactsKey;

std::shared_ptr<const extract::FileFacts> facts(std::string language) {
    auto f = std::make_shared<extract::FileFacts>();
    f->language = std::move(language);
    return f;
}

TEST(FactsCache, KeyFollowsContentAndExtractorVersion) {
    const auto& py = test::language("python");
    const auto& rb = test::language("ruby");
    EXPECT_EQ(extract::facts_key(py, "x = 1"), extract::facts_key(py, "x = 1"));
    EXPECT_NE(extract::facts_key(py, "x = 1"), extract::facts_key(py, "x = 2"));
    EXPECT_NE(extract::facts_key(py, "x = 1"), extract::facts_key(rb, "x = 1"));
}

TEST(FactsCache, HitsMissesAndEvictsLeastRecentlyUsed) {
    FactsCache cache(2);
    const FactsKey a{{1, 1}, 7};
    const FactsKey b{{2, 2}, 7};
    const FactsKey c{{3, 3}, 7};
    EXPECT_EQ(cache.find(a), nullptr);
    cache.insert(a, facts("a"));
    cache.insert(b, facts("b"));
    ASSERT_NE(cache.find(a), nullptr); // a is now most recent
    cache.insert(c, facts("c"));       // evicts b
    EXPECT_EQ(cache.size(), 2U);
    EXPECT_EQ(cache.find(b), nullptr);
    EXPECT_EQ(cache.find(a)->language, "a");
    EXPECT_EQ(cache.find(c)->language, "c");
    // Same content under another extractor version is a different entry.
    EXPECT_EQ(cache.find(FactsKey{{1, 1}, 8}), nullptr);
}

TEST(FactsCache, RejectsZeroCapacityAndNullFacts) {
    EXPECT_THROW(FactsCache{0}, ulsp::core::InvariantError);
    FactsCache cache(1);
    EXPECT_THROW(cache.insert(FactsKey{}, nullptr), ulsp::core::InvariantError);
}

} // namespace
