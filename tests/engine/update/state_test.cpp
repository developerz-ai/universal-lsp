// `update.json`: what a person chose survives, whichever version of ulsp wrote it, whoever
// writes at the same time, and whatever else ends up in its place.
#include "../core/temp_dir.hpp"
#include "engine/core/handles.hpp"
#include "engine/update/state.hpp"

#include <gtest/gtest.h>
#include <yyjson.h>

#include <fstream>
#include <sstream>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using ulsp::update::change_state;
using ulsp::update::load_state;
using ulsp::update::parse_utc;
using ulsp::update::parse_version;
using ulsp::update::state_file;
using ulsp::update::UpdateState;
using ulsp::update::WallTime;

std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

void spit(const fs::path& path, std::string_view bytes) {
    std::ofstream(path, std::ios::binary | std::ios::trunc) << bytes;
}

UpdateState every_field() {
    UpdateState state;
    state.notice = true;
    state.last_check = WallTime{1'766'600'000s};
    state.retry_busy = true;
    state.automatic = false;
    state.pinned = *parse_version("1.0.1");
    state.skipped = *parse_version("1.0.2-beta.1");
    state.last_result = "failed: \"quoted\"";
    state.next_major = *parse_version("2.0.0");
    state.last_update = {*parse_version("1.0.0"), *parse_version("1.0.1"), WallTime{42s}};
    return state;
}

TEST(EngineUpdateState, IsTheDefaultWhereNothingWasWritten) {
    const ulsp::test::TempDir dir;
    const auto state = load_state(dir.path());
    ASSERT_TRUE(state);
    EXPECT_EQ(state.value(), UpdateState{});
    EXPECT_TRUE(state.value().automatic);
    EXPECT_FALSE(state.value().notice);
    EXPECT_FALSE(state.value().retry_busy);
    // Nothing chosen, nothing written.
    ASSERT_TRUE(change_state(dir.path(), [](UpdateState& s) { s.automatic = true; }));
    EXPECT_FALSE(fs::exists(state_file(dir.path())));
}

TEST(EngineUpdateState, EveryFieldComesBack) {
    const ulsp::test::TempDir scratch;
    const fs::path dir = scratch.path() / "made" / "for it";
    ASSERT_TRUE(change_state(dir, [](UpdateState& s) { s = every_field(); }));
    const auto state = load_state(dir);
    ASSERT_TRUE(state) << state.error().what();
    EXPECT_EQ(state.value(), every_field());
#if !defined(_WIN32)
    EXPECT_EQ(fs::status(dir).permissions(), fs::perms::owner_all);
#endif
    // Taken back, a choice leaves no key behind.
    ASSERT_TRUE(change_state(dir, [](UpdateState& s) { s = UpdateState{}; }));
    EXPECT_EQ(slurp(state_file(dir)), "{\"notice\":false,\"auto\":true}\n");
    EXPECT_FALSE(load_state(dir).value().retry_busy);
}

TEST(EngineUpdateState, AFileOf100IsRead) {
    const ulsp::test::TempDir dir;
    spit(state_file(dir.path()), "{\"notice\":true,\"last_check\":1766600000}\n");
    const auto state = load_state(dir.path());
    ASSERT_TRUE(state) << state.error().what();
    EXPECT_TRUE(state.value().notice);
    EXPECT_EQ(state.value().last_check, WallTime{1'766'600'000s});
    EXPECT_TRUE(state.value().automatic) << "it had no such choice";
    EXPECT_FALSE(state.value().retry_busy);
}

// `ulsp update --rollback` puts 1.0.0 back on this version's file. What 1.0.0 does with it:
// yyjson_read with no flags, the root an object, `notice` a boolean, `last_check` an integer.
TEST(EngineUpdateState, ItsFileIsOneThat100Reads) {
    const ulsp::test::TempDir dir;
    ASSERT_TRUE(change_state(dir.path(), [](UpdateState& s) { s = every_field(); }));
    const std::string json = slurp(state_file(dir.path()));
    const ulsp::core::YyjsonDoc doc(yyjson_read(json.data(), json.size(), 0));
    ASSERT_TRUE(doc) << json;
    yyjson_val* root = yyjson_doc_get_root(doc.get());
    ASSERT_TRUE(yyjson_is_obj(root));
    EXPECT_TRUE(yyjson_is_true(yyjson_obj_get(root, "notice")));
    EXPECT_TRUE(yyjson_is_true(yyjson_obj_get(root, "retry_busy")));
    EXPECT_TRUE(yyjson_is_int(yyjson_obj_get(root, "last_check")));
    EXPECT_EQ(yyjson_get_sint(yyjson_obj_get(root, "last_check")), 1'766'600'000);
}

TEST(EngineUpdateState, WhatALaterVersionWroteStays) {
    const ulsp::test::TempDir dir;
    spit(state_file(dir.path()), R"({"auto":false,"ring":{"of":"tomorrow"}})");
    ASSERT_TRUE(change_state(dir.path(), [](UpdateState& s) { s.notice = true; }));
    const std::string json = slurp(state_file(dir.path()));
    EXPECT_NE(json.find(R"("ring":{"of":"tomorrow"})"), std::string::npos) << json;
    EXPECT_NE(json.find(R"("auto":false)"), std::string::npos) << json;
    EXPECT_TRUE(load_state(dir.path()).value().notice);
}

// A choice that cannot be read is not "no choice": `--auto off` may be what is in there.
TEST(EngineUpdateState, WhatIsNoStateIsAnErrorThatNamesTheFileAndIsLeftAsItIs) {
    for (const std::string& garbage :
         std::vector<std::string>{"",
                                  "[corrupt",
                                  "[]",
                                  "null",
                                  "\"auto\"",
                                  std::string(3, '\0'),
                                  "\xff\xfe{}",
                                  R"({"auto":"off"})",
                                  R"({"auto":0})",
                                  R"({"retry_busy":1})",
                                  R"({"notice":1})",
                                  R"({"last_check":"today"})",
                                  R"({"last_check":-1})",
                                  R"({"last_check":9223372036854775807})",
                                  R"({"last_check":18446744073709551615})",
                                  R"({"pinned":"latest"})",
                                  R"({"pinned":1})",
                                  R"({"skipped":""})",
                                  R"({"last_result":[]})",
                                  R"({"last_update":{}})",
                                  R"({"last_update":"1.0.1"})",
                                  R"({"last_update":{"from":"1.0.0","to":"1.0.1"}})",
                                  "{\"last_result\":\"" + std::string(200'000, 'x') + "\"}"}) {
        const ulsp::test::TempDir dir;
        const fs::path file = state_file(dir.path());
        spit(file, garbage);
        const auto state = load_state(dir.path());
        ASSERT_FALSE(state) << garbage.substr(0, 60);
        EXPECT_TRUE(state.error().problem().starts_with(file.string())) << state.error().what();
        EXPECT_NE(state.error().fix(), "");
        EXPECT_FALSE(change_state(dir.path(), [](UpdateState& s) { s.notice = true; }));
        EXPECT_EQ(slurp(file), garbage);
    }
}

TEST(EngineUpdateState, SomethingElseInItsPlaceIsNeitherReadNorWaitedFor) {
    const ulsp::test::TempDir dir;
    const fs::path file = state_file(dir.path());
    fs::create_directory(file);
    EXPECT_FALSE(load_state(dir.path()));
    EXPECT_FALSE(change_state(dir.path(), [](UpdateState& s) { s.notice = true; }));
#if !defined(_WIN32)
    fs::remove(file);
    ASSERT_EQ(::mkfifo(file.c_str(), 0600), 0);
    EXPECT_FALSE(load_state(dir.path())) << "a session does not hang on it";
    fs::remove(file);
    fs::create_symlink(dir.path() / "nowhere", file);
    EXPECT_FALSE(load_state(dir.path()));
#endif
}

// One killed as it wrote, of this version or of 1.0.0, leaves its staged file.
TEST(EngineUpdateState, AWriteThatWasCutShortIsNoObstacle) {
    const ulsp::test::TempDir dir;
    spit(dir.path() / "update.json.next", "{\"auto\":fal");
    spit(dir.path() / "update.json.new", "{\"notice\":tr");
    ASSERT_TRUE(change_state(dir.path(), [](UpdateState& s) { s.automatic = false; }));
    EXPECT_FALSE(load_state(dir.path()).value().automatic);
    EXPECT_FALSE(fs::exists(dir.path() / "update.json.next"));
}

// A session writes the time as a person types `--auto off`: neither is lost.
TEST(EngineUpdateState, ChangesAtTheSameTimeAreAllKept) {
    const ulsp::test::TempDir dir;
    constexpr int writers = 8;
    constexpr int each = 10;
    {
        std::vector<std::jthread> threads;
        for (int i = 0; i < writers; ++i) {
            threads.emplace_back([&] {
                for (int n = 0; n < each; ++n) {
                    const auto done = change_state(dir.path(), [](UpdateState& s) {
                        s.last_check = s.last_check.value_or(WallTime{}) + 1s;
                    });
                    EXPECT_TRUE(done) << done.error().what();
                }
            });
        }
    }
    EXPECT_EQ(load_state(dir.path()).value().last_check, WallTime{1s * writers * each});
}

TEST(EngineUpdateState, TimesAreWrittenAndReadAsGitHubWritesThem) {
    const WallTime time{1'766'644'200s};
    EXPECT_EQ(ulsp::update::utc_text(time), "2025-12-25T06:30:00Z");
    EXPECT_EQ(parse_utc("2025-12-25T06:30:00Z"), time);
    EXPECT_EQ(parse_utc("2028-02-29T23:59:59Z"), WallTime{1'835'481'599s});
    for (const char* wrong :
         {"", "yesterday", "2025-12-25", "2025-12-25T06:30:00", "2025-12-25 06:30:00Z",
          "2025-12-25T06:30:00+01:00", "2025-13-01T00:00:00Z", "2025-02-29T00:00:00Z",
          "2025-12-25T24:00:00Z", "2025-12-25T06:60:00Z", "0000-01-01T00:00:00Z",
          "9999-12-31T23:59:59Z", "2025-12-25T06:3a:00Z", "2025-12-25T06:30:00Z "}) {
        EXPECT_FALSE(parse_utc(wrong)) << wrong;
    }
}

#if defined(_WIN32)
// `ulsp doctor`, or a virus scanner, had the file open at the moment an update was done: the new
// ulsp was in place, and nothing said so.
TEST(EngineUpdateState, IsWrittenOnceWhoReadsItIsDone) {
    const ulsp::test::TempDir dir;
    ASSERT_TRUE(change_state(dir.path(), [](UpdateState& state) { state.last_result = "old"; }));
    auto reader = ulsp::core::own_handle(::CreateFileW(state_file(dir.path()).c_str(), GENERIC_READ,
                                                       FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                                       FILE_ATTRIBUTE_NORMAL, nullptr));
    ASSERT_NE(reader, nullptr);
    std::jthread done([&] {
        fs::path staged = state_file(dir.path());
        staged += ".next";
        while (!fs::exists(staged)) { // the new text, which stays there until it can be moved
            std::this_thread::yield();
        }
        reader.reset();
    });
    ASSERT_TRUE(change_state(dir.path(), [](UpdateState& state) { state.last_result = "new"; }));
    EXPECT_EQ(load_state(dir.path()).value().last_result, "new");
}
#endif

} // namespace
