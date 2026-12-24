// The short lists of the resolver's tables (src/resolve/short_list.hpp) against a vector.
#include "analysis/resolve/types.hpp"
#include "resolve/short_list.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <random>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using analysis::resolve::ShortList;

struct Pair {
    std::uint32_t file;
    std::uint32_t name;

    friend bool operator==(const Pair&, const Pair&) = default;
};

template <class T>
std::vector<T> rows(const ShortList<T>& list) {
    return {list.rows().begin(), list.rows().end()};
}

template <class T, class Make>
void is_a_vector(Make&& make) {
    std::mt19937 random(7);
    for (int run = 0; run < 200; ++run) {
        ShortList<T> list;
        std::vector<T> expected;
        for (int step = 0; step < 60; ++step) {
            const auto value = static_cast<std::uint32_t>(random() % 12);
            if (random() % 5 == 0 && !expected.empty()) {
                const auto at = random() % expected.size();
                list.erase(at);
                expected.erase(expected.begin() + static_cast<std::ptrdiff_t>(at));
            } else if (random() % 5 == 0) {
                const auto gone = [&](const T& each) { return each == make(value); };
                list.erase_if(gone);
                std::erase_if(expected, gone);
            } else {
                const auto at = random() % (expected.size() + 1);
                list.insert(at, make(value));
                expected.insert(expected.begin() + static_cast<std::ptrdiff_t>(at), make(value));
            }
            ASSERT_EQ(rows(list), expected);
            ASSERT_EQ(list.empty(), expected.empty());
        }
        ShortList<T> moved(std::move(list));
        ASSERT_EQ(rows(moved), expected);
        ShortList<T> other;
        other.push_back(make(1));
        other = std::move(moved); // a table fills the place of what it erases
        ASSERT_EQ(rows(other), expected);
    }
}

TEST(ShortList, IsAVectorOfFiles) {
    is_a_vector<std::uint32_t>([](std::uint32_t v) { return v; });
}

TEST(ShortList, IsAVectorOfPairs) {
    is_a_vector<Pair>([](std::uint32_t v) { return Pair{v, v + 1}; });
}

TEST(ShortList, KeepsTheFirstRowsWithoutAnAllocation) {
    static_assert(sizeof(ShortList<std::uint32_t>) == 16 && sizeof(ShortList<Pair>) == 16);
    static_assert(ShortList<std::uint32_t>::kHere == 2 && ShortList<Pair>::kHere == 1);
    ShortList<std::uint32_t> list;
    list.push_back(3);
    list.push_back(4);
    const auto* first = reinterpret_cast<const std::byte*>(list.rows().data());
    const auto* self = reinterpret_cast<const std::byte*>(&list);
    EXPECT_TRUE(first >= self && first < self + sizeof(list));
}

} // namespace
} // namespace ulsp::test
