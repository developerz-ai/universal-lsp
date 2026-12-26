// What a stat proves of a file, and what is done about one it proves nothing of (FileTable:
// `proves`, `take_due`, `confirm`, `doubt`). An answer that leaves a file closed rests on it,
// and so does a sync that finds nothing changed. No clock here but numbers.
#include "engine/core/hash.hpp"
#include "engine/workspace/file_table.hpp"
#include "workspace/dir_reader.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace {

using namespace ulsp::workspace;
using ulsp::core::FileId;
using ulsp::core::hash128;

constexpr std::int64_t second = 1'000'000'000;
constexpr std::uint64_t mebibyte = 1U << 20U;
const FileId a{0};

/// Three bytes, all of them as they came.
ObservedFile seen(std::string path, std::int64_t mtime_ns, std::int64_t change_ns,
                  std::string_view bytes = "one") {
    return {std::move(path),
            FileStat{bytes.size(), mtime_ns, 4, change_ns},
            {hash128(bytes), false},
            0,
            {}};
}

void put(FileTable& table, ObservedFile file, std::int64_t verified_ns) {
    std::vector<ObservedFile> files;
    files.push_back(std::move(file));
    static_cast<void>(table.apply(std::move(files), {}, verified_ns));
}

TEST(EngineRacyClean, AStatProvesNothingUntilEveryLaterWriteShowsInIt) {
    const auto at = [](std::int64_t mtime_ns, std::int64_t change_ns) {
        return FileStat{3, mtime_ns, 4, change_ns};
    };
    EXPECT_TRUE(proves(at(100 * second, 100 * second), 102 * second + 1));
    // FAT keeps the mtime in steps of 2 s: until then another write can get the same one.
    EXPECT_FALSE(proves(at(100 * second, 100 * second), 102 * second));
    EXPECT_FALSE(proves(at(100 * second, 100 * second), 100 * second));
    EXPECT_FALSE(proves(at(100 * second, 100 * second), 40 * second)) << "the clock was behind";
    EXPECT_FALSE(proves(at(5 * second, 100 * second), 101 * second))
        << "`cp -p` a moment ago: a second one could look the same";
    EXPECT_TRUE(proves(at(100 * second, 0), 103 * second)) << "a file system with no change time";
    EXPECT_FALSE(proves(at(100 * second, 0), 101 * second));
    EXPECT_FALSE(proves(at(900 * second, 100 * second), 200 * second)) << "`touch -d tomorrow`";
    constexpr auto last = std::numeric_limits<std::int64_t>::max();
    EXPECT_FALSE(proves(at(last, 0), last));
    for (const std::int64_t mtime_ns : {std::int64_t{0}, 100 * second, -last, never_verified}) {
        EXPECT_FALSE(proves(at(mtime_ns, 0), never_verified)) << mtime_ns;
    }
}

// FAT and exFAT have no change time, which Windows gives as 0. Taken for a time, it ended up in
// the year 2185, and such a file was read again for every question.
TEST(EngineRacyClean, ATimeOfWindowsThatIsNoneStaysNone) {
    constexpr std::int64_t epoch = 116'444'736'000'000'000; // 1970, in ticks since 1601
    constexpr std::int64_t ticks_a_second = 10'000'000;
    using Limits = std::numeric_limits<std::int64_t>;
    EXPECT_EQ(detail::unix_ns(0), 0);
    EXPECT_EQ(detail::unix_ns(epoch), 0);
    EXPECT_EQ(detail::unix_ns(epoch + 100 * ticks_a_second), 100 * second);
    EXPECT_EQ(detail::unix_ns(epoch - 100 * ticks_a_second), -100 * second) << "1969 is a time";
    EXPECT_GT(detail::unix_ns(Limits::max()), Limits::max() - 100) << "what is past 2262";
    EXPECT_LT(detail::unix_ns(1), Limits::min() + 100) << "what is before 1677";
    EXPECT_LT(detail::unix_ns(Limits::min()), Limits::min() + 100);
    EXPECT_TRUE(proves({3, 100 * second, 0, detail::unix_ns(0)}, 103 * second));
}

TEST(EngineRacyClean, AFileReadTooSoonIsDueOnceWhenTheMomentsAreOver) {
    FileTable table;
    put(table, seen("a.c", 100 * second, 100 * second), 100 * second);
    EXPECT_EQ(table.signature(a), 0U);
    EXPECT_TRUE(table.take_due(102 * second, 9, mebibyte).empty());
    EXPECT_EQ(table.take_due(102 * second + 1, 9, mebibyte), std::vector{a});
    EXPECT_TRUE(table.take_due(900 * second, 9, mebibyte).empty()) << "handed out once";

    table.confirm(a, 103 * second);
    EXPECT_TRUE(table.unchanged(a, table.stat(a)));
    EXPECT_EQ(table.signature(a), signature_of(table.stat(a)));
    EXPECT_TRUE(table.take_due(900 * second, 9, mebibyte).empty());
    EXPECT_EQ(table.stored().at(0).verified_ns, 103 * second) << "the next process has it too";
    for (const FileStat& other :
         {FileStat{3, 100 * second, 4, 104 * second}, FileStat{3, 101 * second, 4, 100 * second}}) {
        EXPECT_FALSE(table.unchanged(a, other));
        EXPECT_NE(table.signature(a), signature_of(other));
    }
}

TEST(EngineRacyClean, ThoseThatWaitedLongestComeFirstAndNotAllAtOnce) {
    FileTable table;
    std::vector<ObservedFile> files;
    for (std::int64_t i = 0; i < 6; ++i) {
        files.push_back(seen("f" + std::to_string(i), 100 * second, (106 - i) * second));
    }
    files.push_back(seen("proven", 100 * second, 100 * second));
    static_cast<void>(table.apply(std::move(files), {}, 103 * second));
    const auto names = [&](std::int64_t now_ns, std::size_t most, std::uint64_t bytes) {
        std::vector<std::string> out;
        for (const FileId file : table.take_due(now_ns, most, bytes)) {
            out.push_back(table.path(file));
        }
        return out;
    };
    using Names = std::vector<std::string>;
    EXPECT_EQ(names(103 * second, 9, mebibyte), Names{}) << "the first was touched at 101 s";
    EXPECT_EQ(names(105 * second, 9, mebibyte), (Names{"f5", "f4"}));
    EXPECT_EQ(names(900 * second, 2, mebibyte), (Names{"f3", "f2"})) << "two files";
    EXPECT_EQ(names(900 * second, 9, 3), Names{"f1"}) << "three bytes, and what completes them";
    EXPECT_EQ(names(900 * second, 9, mebibyte), Names{"f0"});
}

TEST(EngineRacyClean, WhatIsNoLongerWhatWasReadIsNotHandedOut) {
    FileTable table;
    put(table, seen("a.c", 100 * second, 100 * second), 100 * second);
    put(table, seen("b.c", 100 * second, 100 * second, "two"), 100 * second);
    const std::vector<std::string> gone = {"a.c"};
    static_cast<void>(table.apply({}, gone, 101 * second));
    put(table, seen("b.c", 105 * second, 105 * second, "new"), 105 * second);
    EXPECT_TRUE(table.take_due(106 * second, 9, mebibyte).empty());
    EXPECT_EQ(table.take_due(108 * second, 9, mebibyte), std::vector{FileId{1}});

    // Parsed in the middle of a write: no event need come for it.
    table.confirm(FileId{1}, 108 * second);
    table.read_as(FileId{1}, hash128("torn"));
    EXPECT_EQ(table.take_due(108 * second, 9, mebibyte), std::vector{FileId{1}});
}

// The daemon was killed before it looked again: the table it saved says so.
TEST(EngineRacyClean, ATableThatWasSavedStillWaits) {
    FileTable saved;
    put(saved, seen("a.c", 100 * second, 100 * second), 100 * second);
    put(saved, seen("b.c", 50 * second, 50 * second), 100 * second);
    FileTable table = FileTable::restore(saved.stored());
    EXPECT_EQ(table.last_verified(), 100 * second);
    EXPECT_FALSE(table.unchanged(a, table.stat(a)));
    EXPECT_TRUE(table.unchanged(FileId{1}, table.stat(FileId{1})));
    EXPECT_EQ(table.take_due(200 * second, 9, mebibyte), std::vector{a});
}

TEST(EngineRacyClean, AClockSetBackTakesTheProofFromWhatWasTouchedSince) {
    FileTable table;
    EXPECT_EQ(table.last_verified(), never_verified);
    put(table, seen("a.c", 100 * second, 100 * second), 110 * second);
    EXPECT_FALSE(table.doubt(103 * second)) << "not that far back";
    EXPECT_TRUE(table.unchanged(a, table.stat(a)));
    EXPECT_TRUE(table.doubt(101 * second));
    EXPECT_FALSE(table.unchanged(a, table.stat(a)));
    EXPECT_FALSE(table.doubt(101 * second)) << "nothing is left to doubt";
    EXPECT_TRUE(table.take_due(102 * second, 9, mebibyte).empty());
    EXPECT_EQ(table.take_due(103 * second, 9, mebibyte), std::vector{a}) << "proven anew then";
}

/// One file on a file system that counts in steps of `step`, and the clock it is stamped by.
struct Disk {
    std::int64_t step = 1;
    bool has_change_time = true;
    std::int64_t now = 1'000'000 * second;
    int text = 0;
    FileStat stat{1, 0, 7, 0};

    std::int64_t stamp() const { return now - (now % step); }

    void touch(std::int64_t mtime_ns) {
        stat.mtime_ns = mtime_ns;
        stat.change_ns = has_change_time ? stamp() : mtime_ns;
    }

    void write(int bytes) {
        text = bytes;
        touch(stamp());
    }
};

/// Writes, looks and jumps of the clock in a random order, always the same one.
class Simulation {
public:
    Simulation(std::int64_t step, bool has_change_time)
        : disk_{.step = step, .has_change_time = has_change_time} {
        disk_.write(0);
        old_times_.fill(disk_.stat.mtime_ns);
        look(false);
    }

    void go_on() {
        switch (pick(6)) {
        case 0:
        case 1:
            disk_.now += a_while();
            break;
        case 2:
            disk_.write(any_text());
            old_times_[pick(4)] = disk_.stat.mtime_ns;
            break;
        case 3: // `touch -r`, `cp -p`: seen where there is a change time, and only there
            if (disk_.has_change_time) {
                disk_.text = any_text();
                disk_.touch(old_times_[pick(4)]);
            }
            break;
        case 4:
            look(pick(2) == 0);
            break;
        default:
            if (pick(20) == 0) {
                disk_.now -= a_while();
                set_back_to_ = std::min(set_back_to_.value_or(disk_.now), disk_.now);
            }
            break;
        }
    }

    /// The next look notices a clock that was set back: until then the table is not asked.
    bool proven() const { return !set_back_to_ && table_.unchanged(a, disk_.stat); }

    bool right() const { return table_.hash(a) == hash128(std::to_string(disk_.text)); }

private:
    std::uint32_t pick(std::uint32_t below) {
        return static_cast<std::uint32_t>(random_()) % below;
    }

    int any_text() { return static_cast<int>(pick(3)); }

    std::int64_t a_while() {
        constexpr std::array<std::int64_t, 7> spans{0,          1,          3'000'000, second / 2,
                                                    1 * second, 2 * second, 5 * second};
        return spans[pick(spans.size())];
    }

    /// What another process does between two steps of a look.
    void meanwhile() {
        if (pick(3) == 0) {
            disk_.now += pick(2) == 0 ? 0 : 3'000'000;
            disk_.write(any_text());
        }
    }

    /// As Workspace::commit does it, or Workspace::look_again.
    void look(bool second_look) {
        if (set_back_to_) {
            static_cast<void>(table_.doubt(*set_back_to_));
            set_back_to_.reset();
        }
        const std::int64_t verified = disk_.now;
        if (second_look && table_.take_due(verified, 1, 1).empty()) {
            return;
        }
        meanwhile();
        const FileStat stat = disk_.stat;
        meanwhile();
        const auto read = hash128(std::to_string(disk_.text));
        if (second_look && stat == table_.stat(a) && read == table_.hash(a)) {
            table_.confirm(a, verified);
            return;
        }
        std::vector<ObservedFile> files;
        files.push_back({"a.c", stat, {read, false}, 0, {}});
        static_cast<void>(table_.apply(std::move(files), {}, verified));
    }

    std::mt19937 random_{20261225}; // the same each time
    Disk disk_;
    FileTable table_;
    std::array<std::int64_t, 4> old_times_{};
    std::optional<std::int64_t> set_back_to_;
};

// Every order of writes, looks and times that forty thousand steps come upon, on each kind of
// file system: whenever the table says that a file is unchanged, it is.
TEST(EngineRacyClean, NoOrderOfWritesAndLooksIsTakenForUnchanged) {
    for (const std::int64_t step : {std::int64_t{1}, std::int64_t{4'000'000}, second, 2 * second}) {
        for (const bool has_change_time : {true, false}) {
            SCOPED_TRACE("steps of " + std::to_string(step) +
                         (has_change_time ? " ns" : " ns, no change time"));
            Simulation simulation(step, has_change_time);
            std::size_t proven = 0;
            std::size_t wrong = 0;
            for (int i = 0; i < 40'000; ++i) {
                simulation.go_on();
                wrong += simulation.right() ? 0U : 1U;
                if (simulation.proven()) {
                    ++proven;
                    ASSERT_TRUE(simulation.right()) << "step " << i;
                }
            }
            EXPECT_GT(proven, 1000U) << "or this shows nothing";
            EXPECT_GT(wrong, 1000U);
        }
    }
}

} // namespace
