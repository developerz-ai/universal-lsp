#include "engine/core/handles.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <utility>

#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace {

// A counting fake standing in for a C library: handles are slots in a static
// table, and the "free" function counts calls per slot.
struct FakeResource {
    int frees = 0;
};

std::array<FakeResource, 4> resources;

void free_fake(FakeResource* resource) {
    ++resource->frees;
}

using FakeHandle = ulsp::core::Handle<FakeResource, free_fake>;

class EngineHandles : public testing::Test {
protected:
    void SetUp() override { resources = {}; }
};

TEST_F(EngineHandles, FreesExactlyOnceOnScopeExit) {
    { const FakeHandle h(&resources[0]); }
    EXPECT_EQ(resources[0].frees, 1);
}

TEST_F(EngineHandles, MoveTransfersWithoutAnExtraFree) {
    {
        FakeHandle a(&resources[0]);
        FakeHandle b = std::move(a);
        EXPECT_EQ(resources[0].frees, 0);
        FakeHandle c(&resources[1]);
        c = std::move(b); // releases resource 1
        EXPECT_EQ(resources[1].frees, 1);
        EXPECT_EQ(resources[0].frees, 0);
    }
    EXPECT_EQ(resources[0].frees, 1);
    EXPECT_EQ(resources[1].frees, 1);
}

TEST_F(EngineHandles, NullIsNeverFreed) {
    { const FakeHandle h; }
    for (const auto& r : resources) {
        EXPECT_EQ(r.frees, 0);
    }
}

#if !defined(_WIN32)
TEST_F(EngineHandles, UniqueFdClosesOnceAndMovesOwnership) {
    int raw = -1;
    {
        ulsp::core::UniqueFd fd(::open("/dev/null", O_RDONLY | O_CLOEXEC));
        ASSERT_TRUE(fd.valid());
        raw = fd.get();
        const ulsp::core::UniqueFd moved = std::move(fd);
        EXPECT_EQ(moved.get(), raw);
        EXPECT_NE(::fcntl(raw, F_GETFD), -1);
    }
    EXPECT_EQ(::fcntl(raw, F_GETFD), -1); // closed by `moved`, and only by it
}

TEST_F(EngineHandles, UniqueFdSaysWhetherTheCloseFailed) {
    ulsp::core::UniqueFd fd(::open("/dev/null", O_RDONLY | O_CLOEXEC));
    ASSERT_TRUE(fd.valid());
    const int raw = fd.get();
    ulsp::core::UniqueFd twin(raw);
    EXPECT_TRUE(fd.close());
    EXPECT_FALSE(fd.valid());
    EXPECT_EQ(::fcntl(raw, F_GETFD), -1);
    EXPECT_FALSE(twin.close()); // already closed: the kernel refuses
    EXPECT_EQ(errno, EBADF);
    EXPECT_FALSE(twin.valid());
}

TEST_F(EngineHandles, AReleasedUniqueFdLeavesTheDescriptorOpen) {
    int raw = -1;
    {
        ulsp::core::UniqueFd fd(::open("/dev/null", O_RDONLY | O_CLOEXEC));
        ASSERT_TRUE(fd.valid());
        raw = fd.release();
        EXPECT_FALSE(fd.valid());
    }
    EXPECT_NE(::fcntl(raw, F_GETFD), -1);
    EXPECT_EQ(::close(raw), 0);
}
#else
TEST_F(EngineHandles, BothWaysWindowsSpellsNoHandleAreEmpty) {
    EXPECT_FALSE(ulsp::core::own_handle(nullptr));
    EXPECT_FALSE(ulsp::core::own_handle(reinterpret_cast<void*>(std::intptr_t{-1})));
}
#endif

} // namespace
