// The settings of the allocator the `ulsp` binary runs on.
#include "allocator.hpp"

#include <gtest/gtest.h>
#include <mimalloc.h>

namespace ulsp::test {
namespace {

TEST(Allocator, FreedPagesStayLongEnoughForTheNextFile) {
    const long before = mi_option_get(mi_option_purge_delay);
    ASSERT_EQ(before, 10) << "mimalloc has another default now: measure a cold index with it";
    cli::set_up_allocator();
    EXPECT_EQ(mi_option_get(mi_option_purge_delay), 100);
}

} // namespace
} // namespace ulsp::test
