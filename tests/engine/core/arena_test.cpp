#include "engine/core/arena.hpp"
#include "engine/core/error.hpp"

#include <gtest/gtest.h>

#include <memory_resource>
#include <string>
#include <vector>

namespace {

using ulsp::core::ArenaScope;
using ulsp::core::JobArena;

TEST(EngineArena, ScopeEndFreesSoTheNextJobReusesTheBlock) {
    JobArena arena;
    void* first = nullptr;
    {
        ArenaScope scope(arena);
        first = scope.resource()->allocate(64, 8);
        (void)scope.resource()->allocate(4096, 8);
    }
    ArenaScope scope(arena);
    EXPECT_EQ(scope.resource()->allocate(64, 8), first);
}

TEST(EngineArena, OverflowPastTheBlockStillAllocatesAndIsFreed) {
    JobArena arena;
    ArenaScope scope(arena);
    std::pmr::vector<char> big(JobArena::block_size * 3, 'x', scope.resource());
    EXPECT_EQ(big.back(), 'x');
}

TEST(EngineArena, PmrContainersUseTheScope) {
    JobArena arena;
    ArenaScope scope(arena);
    std::pmr::vector<std::pmr::string> words(scope.resource());
    for (int i = 0; i < 1000; ++i) {
        words.emplace_back("a word long enough to skip the small-string buffer");
    }
    EXPECT_EQ(words.size(), 1000U);
}

TEST(EngineArena, NestedScopesAreAnInvariantError) {
    JobArena arena;
    ArenaScope outer(arena);
    EXPECT_THROW(ArenaScope inner(arena), ulsp::core::InvariantError);
}

TEST(EngineArena, ThreadArenaIsStablePerThread) {
    EXPECT_EQ(&JobArena::for_this_thread(), &JobArena::for_this_thread());
}

const char* read_through(const char* view) {
    const volatile char* p = view;
    return p[0] == 'z' ? "z" : "other";
}

TEST(EngineArenaDeathTest, ViewOutlivingItsScopeFaultsUnderAsan) {
    if (!JobArena::poisons_on_release) {
        GTEST_SKIP() << "poisoning is the ASan build's job; run `bin/dev asan`";
    }
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    JobArena arena;
    const char* view = nullptr;
    {
        ArenaScope scope(arena);
        auto* bytes = static_cast<char*>(scope.resource()->allocate(16, 1));
        bytes[0] = 'z';
        view = bytes;
    }
    EXPECT_DEATH((void)read_through(view), "use-after-poison");
}

} // namespace
