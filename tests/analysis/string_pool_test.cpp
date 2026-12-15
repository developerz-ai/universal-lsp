// analysis::StringPool: what the resolver interns every name, qualified name
// and type of a workspace into. Ids are dense, views never move, and a string
// costs its bytes plus a bounded overhead — not a std::string and a map node.
#include "analysis/support/strings.hpp"
#include "engine/core/error.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

namespace {

using ulsp::analysis::Sid;
using ulsp::analysis::StringPool;

TEST(StringPool, IdsAreDenseAndAStringHasOne) {
    StringPool pool;
    EXPECT_EQ(pool.size(), 0U);
    EXPECT_EQ(pool.intern("alpha"), 0U);
    EXPECT_EQ(pool.intern(""), 1U);
    EXPECT_EQ(pool.intern("beta"), 2U);
    EXPECT_EQ(pool.intern("alpha"), 0U);
    EXPECT_EQ(pool.intern(""), 1U);
    EXPECT_EQ(pool.size(), 3U);
    EXPECT_EQ(pool.str(0), "alpha");
    EXPECT_EQ(pool.str(1), "");
    EXPECT_EQ(pool.str(2), "beta");
}

TEST(StringPool, FindNeverInterns) {
    StringPool pool;
    EXPECT_EQ(pool.find("alpha"), std::nullopt);
    const Sid alpha = pool.intern("alpha");
    EXPECT_EQ(pool.find("alpha"), alpha);
    EXPECT_EQ(pool.find("alph"), std::nullopt);
    EXPECT_EQ(pool.find("alphas"), std::nullopt);
    EXPECT_EQ(pool.size(), 1U);
}

TEST(StringPool, AStringIsItsBytesNotItsCString) {
    StringPool pool;
    const std::string with_nul("a\0b", 3);
    const Sid id = pool.intern(with_nul);
    EXPECT_NE(pool.intern("a"), id);
    EXPECT_EQ(pool.str(id), with_nul);
    EXPECT_EQ(pool.find(with_nul), id);
}

TEST(StringPool, AViewStaysValidWhileThePoolGrows) {
    StringPool pool;
    const std::string_view first = pool.str(pool.intern("the.first.name"));
    const char* const at = first.data();
    const std::string huge(3U << 20U, 'x');
    const Sid big = pool.intern(huge);
    for (int i = 0; i < 200'000; ++i) {
        pool.intern("django.db.models.name_" + std::to_string(i));
    }
    EXPECT_EQ(pool.str(0).data(), at);
    EXPECT_EQ(first, "the.first.name");
    EXPECT_EQ(pool.str(big), huge);
    EXPECT_EQ(pool.intern(huge), big);
    EXPECT_EQ(pool.size(), 200'002U);
    for (const int i : {0, 1, 4095, 4096, 65'535, 199'999}) {
        const auto name = "django.db.models.name_" + std::to_string(i);
        const auto id = pool.find(name);
        ASSERT_TRUE(id.has_value()) << name;
        EXPECT_EQ(*id, static_cast<Sid>(i + 2));
        EXPECT_EQ(pool.str(*id), name);
    }
}

// A fresh pool's first chunk is small: a string larger than the chunk it
// would open (a 5000-character identifier) must still get room of its own.
TEST(StringPool, AStringLargerThanTheNextChunkFits) {
    for (const std::size_t size : {252U, 253U, 1000U, 5000U, 16'380U, 16'381U, 70'000U}) {
        StringPool pool;
        const std::string before(7, 'b');
        const std::string large(size, 'x');
        const std::string after(300, 'a');
        const Sid b = pool.intern(before);
        const Sid l = pool.intern(large);
        const Sid a = pool.intern(after);
        EXPECT_EQ(pool.str(b), before) << size;
        EXPECT_EQ(pool.str(l), large) << size;
        EXPECT_EQ(pool.str(a), after) << size;
        EXPECT_EQ(pool.find(large), l) << size;
    }
}

TEST(StringPool, AnIdItNeverIssuedThrows) {
    StringPool pool;
    pool.intern("only");
    EXPECT_THROW(pool.str(1), ulsp::core::InvariantError);
}

// The resolver's pool was a std::string in a deque plus a map entry per
// string: ~100 bytes for a 30-byte qualified name, 9.5 MB live on django.
TEST(StringPool, AStringCostsItsBytesAndABoundedOverhead) {
    StringPool pool;
    std::size_t bytes = 0;
    const std::size_t count = 100'000;
    for (std::size_t i = 0; i < count; ++i) {
        const auto name = "package.module.Class.member_" + std::to_string(i);
        bytes += name.size();
        pool.intern(name);
    }
    EXPECT_LE(pool.memory_bytes(), bytes + count * 40);
}

TEST(StringPool, AnEmptyPoolHoldsNoHeap) {
    const StringPool pool;
    EXPECT_EQ(pool.memory_bytes(), 0U);
}

} // namespace
