// What is kept of a scan that ran out of time (engine/index/scan_progress.hpp), where more than one
// question is asked. What one of them goes on from: name_scan_limits_test.cpp.
#include "engine/index/scan_progress.hpp"
#include "name_uses_fixture.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

// A rename that takes a definition in which it found asks anew, of both: two questions in one
// answer, and the time of it is over in the second. The call after that begins with the first
// again.
TEST_F(NameUses, TwoQuestionsOfOneAnswerBothGoOn) {
    Files files{{"app/box.py", "class Box:\n    def error(self):\n        return 1\n"},
                {"app/tin.py", "class Tin:\n    def error(self):\n        return 2\n"}};
    for (int i = 0; i < 12; ++i) {
        files.emplace_back("app/f" + std::to_string(i) + ".py", "def g(x):\n    return x.error\n");
    }
    load(files);
    const std::vector<std::uint32_t> one{node("Box.error")};
    const std::vector<std::uint32_t> both{node("Box.error"), node("Tin.error")};
    indexer::ScanProgress progress;
    bool done = false;
    for (int calls = 0; !done; ++calls) {
        ASSERT_LT(calls, 20) << "each call reads the same files again";
        // Of files that were judged anew, whatever else is forgotten meanwhile.
        const auto after_three = [&, last = progress.files(), judged = std::size_t{0}]() mutable {
            const auto now = progress.files();
            judged += now > last ? now - last : 0;
            last = now;
            return judged >= 3;
        };
        const indexer::NameScan scan{.root = repo(), .expired = after_three, .progress = &progress};
        done = indexer::unexplained_uses(*snap_, one, scan).front().complete &&
               indexer::unexplained_uses(*snap_, both, scan).front().complete;
    }
}

TEST(ScanProgress, KeepsNoMoreThanItMayAndNothingOfAnOlderIndex) {
    indexer::ScanProgress progress(3, 1);
    using Question = indexer::ScanProgress::Question;
    const auto asked = [](std::uint64_t epoch, std::size_t limit) {
        Question out;
        out.root = "/r";
        out.epoch = epoch;
        out.limit = limit;
        return out;
    };
    const auto old = asked(1, 1);
    const auto first = asked(2, 1);
    const auto second = asked(2, 2);
    const auto add = [&](const Question& question, std::uint32_t file) {
        progress.add(question, {.file = file, .group = 0}, {});
    };
    const auto has = [&](const Question& question, std::uint32_t file) {
        return progress.of(question, {.file = file, .group = 0}, {}).has_value();
    };
    progress.ask(old);
    add(old, 1);
    progress.ask(first);
    EXPECT_FALSE(has(old, 1));
    add(old, 2); // of a scan that was not over yet
    EXPECT_EQ(progress.files(), 0U);

    add(first, 1);
    add(first, 2);
    progress.ask(second);
    add(second, 1);
    EXPECT_TRUE(has(first, 1));
    EXPECT_TRUE(has(first, 2));
    EXPECT_TRUE(has(second, 1));
    add(second, 2); // one too many: those asked about longest ago go
    EXPECT_FALSE(has(first, 1));
    EXPECT_TRUE(has(second, 1) && has(second, 2));
    add(second, 3);
    add(second, 4); // the question that is judged loses nothing
    EXPECT_TRUE(has(second, 1) && has(second, 4));
    EXPECT_EQ(progress.files(), 4U);
}

TEST(ScanProgress, TheLastQuestionsStayHoweverManyFilesTheyHave) {
    indexer::ScanProgress progress(3);
    std::vector<indexer::ScanProgress::Question> all(indexer::ScanProgress::least + 1);
    for (std::size_t i = 0; i < all.size(); ++i) {
        all[i].limit = i;
        progress.ask(all[i]);
        for (std::uint32_t file = 0; file < 10; ++file) {
            progress.add(all[i], {.file = file, .group = 0}, {});
        }
    }
    EXPECT_FALSE(progress.of(all.front(), {}, {}));
    for (std::size_t i = 1; i < all.size(); ++i) {
        EXPECT_TRUE(progress.of(all[i], {}, {})) << i;
    }
}

} // namespace
} // namespace ulsp::test
