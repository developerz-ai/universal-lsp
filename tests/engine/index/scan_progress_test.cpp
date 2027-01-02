// What is kept of a scan that ran out of time (engine/index/scan_progress.hpp), where more than one
// question is asked. What one of them goes on from: name_scan_limits_test.cpp.
#include "engine/index/scan_progress.hpp"
#include "index/mutation_safety.hpp"
#include "name_uses_fixture.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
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
    indexer::ScanProgress progress(3 * indexer::ScanProgress::bytes_of({}));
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

// Two of one session, and the older began first: what the newer has judged is not lost to it.
TEST(ScanProgress, AnOlderIndexTakesNothingFromANewer) {
    indexer::ScanProgress progress;
    indexer::ScanProgress::Question newer;
    newer.epoch = 2;
    indexer::ScanProgress::Question older;
    older.epoch = 1;
    progress.ask(newer);
    progress.add(newer, {}, {});
    progress.ask(older);
    EXPECT_TRUE(progress.of(newer, {}, {}));
    progress.add(older, {}, {});
    EXPECT_FALSE(progress.of(older, {}, {}));
    older.root = "/another";
    progress.ask(older);
    progress.add(older, {}, {});
    EXPECT_TRUE(progress.of(older, {}, {}) && progress.of(newer, {}, {}));
}

// What a file adds is counted by its places, and a question by itself: one may be asked that no
// file was ever judged for.
TEST(ScanProgress, CountsPlacesAndQuestions) {
    const auto of_places = [](std::size_t n) {
        indexer::ScanProgress::Kept out;
        out.judged.found.resize(n, {.symbol = 0, .list = nullptr, .use = {.code = "till.open()"}});
        return out;
    };
    indexer::ScanProgress progress(indexer::ScanProgress::bytes_of(of_places(100)));
    std::vector<indexer::ScanProgress::Question> all(indexer::ScanProgress::most_questions + 2);
    for (std::size_t i = 0; i < all.size(); ++i) {
        all[i].limit = i;
    }
    progress.ask(all[0]);
    progress.add(all[0], {}, of_places(60));
    progress.ask(all[1]);
    progress.add(all[1], {}, of_places(30));
    EXPECT_EQ(progress.files(), 2U);
    progress.add(all[1], {}, of_places(60)); // in the place of the 30
    EXPECT_EQ(progress.files(), 1U);
    EXPECT_TRUE(progress.of(all[1], {}, {}));
    auto longer = of_places(60);
    longer.judged.found.back().use.code.append(40 * sizeof(indexer::FoundUse), 'x');
    progress.ask(all[0]);
    progress.add(all[0], {}, longer); // as many, and one with more to keep of its line
    EXPECT_FALSE(progress.of(all[1], {}, {}));
    for (std::size_t i = 2; i < all.size(); ++i) {
        progress.ask(all[i]);
    }
    EXPECT_EQ(progress.files(), 0U); // asked longest ago of as many as may be
}

// 2,600 `new` of one repository took each other in, and each place that might be of any was kept
// for every one of them, with its line: to copy that took all the time of an answer, and the next
// call began no further. One of them is enough, for all are renamed there.
TEST_F(NameUses, OfWhatIsRenamedTogetherAPlaceIsKeptOnce) {
    constexpr std::size_t types = 40; // more than a use has candidates
    constexpr std::size_t users = 10;
    Files files;
    for (std::size_t i = 0; i < types; ++i) {
        const auto n = std::to_string(i);
        files.emplace_back("app/box" + n + ".py",
                           "class Box" + n + ":\n    def open(self):\n        return 1\n");
    }
    for (std::size_t i = 0; i < users; ++i) {
        files.emplace_back("app/use" + std::to_string(i) + ".py",
                           "def g(x):\n    call(\"app.open\")\n    return x.open\n");
    }
    load(files);
    std::vector<std::uint32_t> nodes;
    for (std::size_t i = 0; i < types; ++i) {
        nodes.push_back(node("Box" + std::to_string(i) + ".open"));
    }
    using Lists = std::vector<std::vector<indexer::NameUse> indexer::NameUses::*>;
    const auto places = [&](const std::vector<indexer::NameUses>& each, const Lists& lists) {
        std::pair<std::size_t, std::set<std::pair<std::uint32_t, std::uint32_t>>> out;
        for (const auto& uses : each) {
            EXPECT_TRUE(uses.complete);
            for (const auto list : lists) {
                out.first += (uses.*list).size();
                for (const auto& use : uses.*list) {
                    out.second.emplace(use.file, use.begin);
                }
            }
        }
        return out;
    };
    indexer::ScanProgress progress; // what is kept of one question is no answer to the other
    indexer::NameScan scan{.root = repo(), .limit = 1000, .again = true, .progress = &progress};
    const auto apart = indexer::unexplained_uses(*snap_, nodes, scan);
    const auto [for_each, all] = places(apart, {&indexer::NameUses::unexplained});
    EXPECT_EQ(for_each, types * users);
    EXPECT_EQ(all.size(), users);
    scan.as_one = true;
    for (const auto* asked : {"first", "again, of what is kept"}) {
        SCOPED_TRACE(asked);
        const auto as_one = indexer::unexplained_uses(*snap_, nodes, scan);
        const auto [once, same] = places(as_one, {&indexer::NameUses::unexplained});
        EXPECT_EQ(once, users);
        EXPECT_EQ(same, all);
        EXPECT_EQ(places(as_one, {&indexer::NameUses::quoted}).first, users);
    }
    scan.as_one = false;
    const auto apart_again = indexer::unexplained_uses(*snap_, nodes, scan);
    EXPECT_EQ(places(apart_again, {&indexer::NameUses::unexplained}).first, types * users);
    EXPECT_GT(progress.files(), 0U);
}

// What may hide a name is looked for in each file that may hold it, and that is parsed. A call that
// had no more time there began with the first file again, and none after it came further.
TEST_F(NameUses, TheSearchForWhatHidesANameGoesOn) {
    const std::string text = "import app\n# app.first\n";
    load({{"app.py", "def first():\n    return 1\n"},
          {"a.py", text},
          {"b.py", text},
          {"c.py", text}});
    const std::vector<std::uint32_t> family{node("app.py:first")};
    indexer::ScanProgress progress;
    indexer::NameScan scan{.root = repo(), .progress = &progress};
    const auto stops_at = [&](std::string_view name) {
        const auto blocker = indexer::mutation_blocker(*snap_, family, name, scan);
        return blocker ? blocker->path : "";
    };
    scan.most_parsed = text.size(); // of one of them
    EXPECT_EQ(stops_at("last"), "b.py");
    EXPECT_EQ(stops_at("last"), "c.py");
    EXPECT_EQ(stops_at("last"), "");
    EXPECT_EQ(stops_at("other"), "b.py") << "another question";
    scan.most_parsed = 0;
    EXPECT_EQ(stops_at("last"), "");
    spit(repo() / "b.py", text + "\n");
    EXPECT_EQ(stops_at("last"), "b.py") << "it holds another text now";
    scan.progress = nullptr;
    EXPECT_EQ(stops_at("last"), "a.py");
}

} // namespace
} // namespace ulsp::test
