// What a question asked again parses: nothing, but for a file saved in between
// (engine/index/read_places.hpp). Counted in parses, over the calls an agent makes.
#include "engine/index/read_places.hpp"
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

namespace ulsp::test {
namespace {

constexpr int users = 7;

class McpKnownPlaces : public McpFixture {
protected:
    /// `padding` lines more in each, which take their part of what an answer may parse.
    /// The facts leave open what `tally` in `HOOK` is: only the syntax tells.
    static std::string user(int file, int padding = 0) {
        std::string text =
            "def f" + std::to_string(file) + "(tally):\n    # tally\n    return tally\n";
        text += "\n\nHOOK = 'tally'\n";
        for (int i = 0; i < padding; ++i) {
            text += "# what is said of it takes room\n"; // functions would be symbols to index
        }
        return text;
    }

    static std::string path(int file) { return "kept/user" + std::to_string(file) + ".py"; }

    void start_with_users(int padding = 0) {
        spit(repo() / "kept/core.py", "def tally(rows):\n    return len(rows)\n\n\ndef "
                                      "caller(rows):\n    return tally(rows)\n");
        for (int file = 0; file < users; ++file) {
            spit(repo() / path(file), user(file, padding));
        }
        start();
    }

    std::uint64_t parsed() { return session_->workspace("").latest()->read_places().parses(); }

    /// The texts that one call parsed for its answer.
    std::uint64_t parses_of(const std::string& tool, const std::string& arguments) {
        const auto before = parsed();
        const auto answer = call(tool, arguments);
        EXPECT_FALSE(answer.is_error) << answer.text;
        said_ = answer.text;
        return parsed() - before;
    }

    std::uint64_t explore() { return parses_of("explore", R"({"query":"tally"})"); }

    std::uint64_t relations() { return parses_of("relations", R"({"handle":"tally"})"); }

    std::string said_; // by the last call
};

TEST_F(McpKnownPlaces, ASecondExploreParsesNothing) {
    start_with_users();
    EXPECT_GE(explore(), static_cast<std::uint64_t>(users));
    const auto first = said_;
    EXPECT_EQ(explore(), 0U);
    EXPECT_EQ(said_, first);
    EXPECT_EQ(relations(), 0U) << "another tool, the same files";
}

TEST_F(McpKnownPlaces, ASaveParsesTheSavedFileAlone) {
    start_with_users();
    EXPECT_GE(relations(), static_cast<std::uint64_t>(users));
    EXPECT_EQ(relations(), 0U);
    for (int file = 0; file < 3; ++file) {
        write_file(path(file), user(file) + "\n");
        EXPECT_EQ(relations(), 1U);
        EXPECT_EQ(explore(), 0U);
        write_file("kept/other.py", "def other" + std::to_string(file) + "():\n    return 1\n");
        EXPECT_EQ(relations(), 0U) << "a file that does not write the name";
        EXPECT_EQ(explore(), 0U);
    }
    // What the saved file says now is what counts, and what it said before is not.
    write_file(path(1), "from kept import core\n\n\ndef g(rows):\n    return core.tally(rows)\n");
    EXPECT_LE(relations(), 1U);
    EXPECT_NE(said_.find(path(1)), std::string::npos) << said_;
    write_file(path(1), user(1));
    EXPECT_EQ(relations(), 1U) << "a text it had before went with the version that had it";
    EXPECT_EQ(said_.find(path(1)), std::string::npos) << said_;
}

// An agent that edits one file all day: what the file said before is no file's text any more.
TEST_F(McpKnownPlaces, AFileSavedManyTimesKeepsWhatItSaysNowAlone) {
    start_with_users();
    const auto known = [&]() -> const indexer::ReadPlaces& {
        return session_->workspace("").latest()->read_places();
    };
    (void)relations();
    (void)explore();
    const auto texts = known().size();
    const auto bytes = known().bytes();
    ASSERT_GE(texts, static_cast<std::size_t>(users));
    for (int save = 0; save < 40; ++save) {
        write_file(path(1), user(1) + "# " + std::to_string(100 + save) + "\n");
        EXPECT_EQ(relations(), 1U);
        EXPECT_EQ(explore(), 0U);
        ASSERT_EQ(known().size(), texts) << "after save " << save;
        ASSERT_EQ(known().bytes(), bytes) << "after save " << save;
    }
    // Nor does a file that is gone, or that nobody asks about once it was saved.
    fs::remove(repo() / path(2));
    events_->add(repo(), path(2));
    write_file(path(3), "def other():\n    return 1\n");
    EXPECT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    EXPECT_EQ(known().size(), texts - 2);
    EXPECT_LT(known().bytes(), bytes);
}

// An answer that is about more than the uses parses 64 KiB of files at most. What it has parsed
// costs the next one nothing of that, which so gets to the files the first one left.
TEST_F(McpKnownPlaces, AskedAgainExploreGetsFurther) {
    start_with_users(10'000); // 320 KB each: three of them for one scan
    std::uint64_t all = 0;
    int calls = 0;
    do {
        const auto parsed = explore();
        ASSERT_GT(parsed, 0U) << "stopped with files left: " << said_;
        ASSERT_LT(parsed, static_cast<std::uint64_t>(users));
        all += parsed;
    } while (said_.find("not read: `relations`") != std::string::npos && ++calls < users);
    EXPECT_GT(calls, 0) << "one answer was enough for all: the limit is not tested";
    EXPECT_EQ(said_.find("not read: `relations`"), std::string::npos) << said_;
    EXPECT_GE(all, static_cast<std::uint64_t>(users));
    EXPECT_EQ(explore(), 0U);
}

TEST_F(McpKnownPlaces, TheyCountAsTheWorkspacesMemoryAndGoWithIt) {
    start_with_users();
    auto& host = session_->workspace("");
    const auto index = host.memory_bytes();
    EXPECT_GT(relations(), 0U);
    const auto known = host.latest()->read_places().bytes();
    EXPECT_GT(known, 0U);
    EXPECT_EQ(host.memory_bytes(), index + known);
    EXPECT_EQ(host.status().memory_bytes, index + known);
    const std::weak_ptr<const indexer::IndexSnapshot> snapshot = host.latest();
    host.evict().get();
    EXPECT_EQ(host.memory_bytes(), 0U);
    EXPECT_TRUE(snapshot.expired())
        << "a version of the index, and what is known with it, outlived it";
    EXPECT_FALSE(call("relations", R"({"handle":"tally"})").is_error) << "loaded anew";
    EXPECT_FALSE(call("explore", R"({"query":"tally"})").is_error);
    EXPECT_GT(parsed(), 0U);
}

} // namespace
} // namespace ulsp::test
