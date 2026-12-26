// The first command after an update of ulsp, which comes by itself: the repository has an
// index, of the version before. A question builds this version's and is answered; it does not
// send its owner, or a CI job, to `ulsp init` (docs/engine/cli.md, "After an update").
#include "cli_fixture.hpp"
#include "engine/cache/marker.hpp"
#include "engine/session/cache_writer.hpp"

#include <algorithm>
#include <future>
#include <sstream>
#include <string_view>

namespace ulsp::test {
namespace {

using cli::Exit;

class CliUpdate : public CliFixture {
protected:
    CliUpdate() {
        EXPECT_EQ(run({"init", "--no-marker"}).exit, Exit::ok);
        const auto name = cache::parse_cache_name(cache_dir().filename().string());
        older_ = cache_dir().parent_path() / (name.value().root + "-0.9.0-f12");
        fs::rename(cache_dir(), older_);
    }

    bool built() const { return fs::exists(cache_dir() / cache::index_file); }

    static std::ptrdiff_t lines(const std::string& text) { return std::ranges::count(text, '\n'); }

    fs::path older_;
};

TEST_F(CliUpdate, EveryQuestionIsAnsweredAndSaysOnceThatItBuiltTheIndex) {
    const std::string snapshot = (scratch_.path() / "snapshot").string();
    const std::vector<std::vector<std::string_view>> questions{
        {"search", "parseConfig"},
        {"symbol", "parseConfig"},
        {"relations", "parseConfig"},
        {"impact", "parseConfig"},
        {"path", "main", "defaults"},
        {"affected", "src/config.ts"},
        {"cycles"},
        {"check-docs"},
        {"explore", "parseConfig"},
        {"map"},
        {"sg", "parseConfig($X)", "--lang", "typescript"},
        {"export", "--jsonl", "-"},
        {"index", "snapshot", snapshot},
    };
    for (const auto& question : questions) {
        fs::remove_all(cache_dir());
        const auto first = run(question);
        EXPECT_NE(first.exit, Exit::unusable) << question.front() << ": " << first.err;
        EXPECT_NE(first.err.find("ulsp: indexing "), std::string::npos)
            << question.front() << ": " << first.err;
        EXPECT_NE(first.err.find("0.9.0"), std::string::npos) << first.err;
        EXPECT_TRUE(built()) << question.front();
        fs::remove_all(snapshot);
        const auto again = run(question);
        EXPECT_EQ(again.exit, first.exit) << question.front();
        EXPECT_EQ(again.out, first.out) << question.front();
        EXPECT_EQ(lines(again.err) + 1, lines(first.err)) << question.front() << ": " << first.err;
    }
}

TEST_F(CliUpdate, StdoutHasTheAnswerAloneAndNothingElseIsTouched) {
    const std::string theirs = slurp(older_ / cache::index_file);
    const auto r = run({"relations", "parseConfig", "--json"});
    ASSERT_EQ(r.exit, Exit::ok) << r.err;
    const auto json = r.json();
    EXPECT_EQ(json.root().require("status").as_string(), "ok");
    EXPECT_EQ(json.root().require("data").require("index").require("pending_files").as_int(), 0);
    EXPECT_FALSE(json.root().require("data").require("callers").elements().empty());
    EXPECT_EQ(slurp(older_ / cache::index_file), theirs) << "it goes with the sweep";
    EXPECT_FALSE(fs::exists(cache::marker_path(repo()))) << "`init` and `sync` alone write it";
}

TEST_F(CliUpdate, WhatIsAboutTheIndexBuildsNone) {
    for (const std::vector<std::string_view>& args :
         {std::vector<std::string_view>{"status"}, {"status", "--strict"}, {"doctor"}}) {
        const auto r = run(args);
        EXPECT_FALSE(built()) << args.back();
        EXPECT_EQ(r.err.find("ulsp: indexing "), std::string::npos) << r.err;
    }
    EXPECT_EQ(run({"status"}).exit, Exit::unusable);
}

// Cloned anew, or another project at that path: nobody had this one indexed.
TEST_F(CliUpdate, AnIndexOfAnotherTreeAtThePathIsNoConsent) {
    const fs::path aside = scratch_.path() / "aside"; // kept, so its inode is not given again
    fs::rename(repo(), aside);
    copy_tree(ULSP_POLYGLOT_FIXTURE, repo());
    const auto r = run({"search", "parseConfig"});
    EXPECT_EQ(r.exit, Exit::unusable);
    EXPECT_NE(r.err.find("ulsp init"), std::string::npos) << r.err;
    EXPECT_FALSE(built());
}

// Versions before this one indexed a home directory. That was no consent either.
TEST_F(CliUpdate, AHomeDirectoryThatAnOlderVersionIndexedIsNotIndexedAgain) {
    spit(home() / "a.py", "def alpha():\n    pass\n");
    spit(home() / "ulsp.toml", ""); // makes it a project, so that this version indexes it
    ASSERT_EQ(run({"init", "--no-marker"}, {}, home()).exit, Exit::ok);
    fs::remove(home() / "ulsp.toml");
    const fs::path own = cache::cache_dir_for(home(), cache_env());
    const auto name = cache::parse_cache_name(own.filename().string());
    fs::rename(own, own.parent_path() / (name.value().root + "-1.2.0-f12"));

    const std::string snapshot = (scratch_.path() / "snapshot").string();
    for (const std::vector<std::string_view>& args :
         {std::vector<std::string_view>{"search", "alpha"},
          {"explore", "alpha"},
          {"status"},
          {"sync"},
          {"index", "snapshot", snapshot}}) {
        const auto r = run(args, {}, home());
        EXPECT_EQ(r.exit, Exit::usage) << args.front() << ": " << r.err;
        EXPECT_NE(r.err.find("is your home directory, not a project"), std::string::npos)
            << args.front() << ": " << r.err;
        EXPECT_EQ(r.err.find("ulsp: indexing "), std::string::npos) << r.err;
        EXPECT_FALSE(fs::exists(own)) << args.front();
    }
}

/// Says when a command wrote that it waits for the index.
class Waits : public std::stringbuf {
public:
    std::future<void> said() { return said_.get_future(); }

protected:
    std::streamsize xsputn(const char* text, std::streamsize size) override {
        const std::string_view written(text, static_cast<std::size_t>(size));
        if (!told_ && written.find("waiting for the index of ") != std::string_view::npos) {
            told_ = true;
            said_.set_value();
        }
        return std::stringbuf::xsputn(text, size);
    }

private:
    std::promise<void> said_;
    bool told_ = false;
};

TEST_F(CliUpdate, ASecondCommandWaitsForTheOneThatBuilds) {
    cache::ensure_private_dir(cache_dir());
    session::CacheWriterLock first(cache_dir());
    ASSERT_TRUE(first.try_acquire());
    Waits told;
    const auto waits = told.said();
    std::istringstream in;
    std::ostringstream out;
    std::ostream err(&told);
    const std::vector<std::string_view> args{"symbol", "parseConfig"};
    const cli::CliEnv env{repo(), cache_env(), in, out, err, clock_, {}, {home(), {}}};
    auto second = std::async(std::launch::async, [&] { return cli::run(args, env); });
    EXPECT_EQ(waits.wait_for(std::chrono::minutes{1}), std::future_status::ready);
    EXPECT_FALSE(built());
    first.release(); // it stands at the lock, or it has failed there
    EXPECT_EQ(second.get(), Exit::ok) << told.str();
    EXPECT_TRUE(built());
}

TEST_F(CliUpdate, AWaitThatIsTooLongSaysWhatIsBeingBuilt) {
    core::FakeClock clock;
    told_ = &clock;
    cache::ensure_private_dir(cache_dir());
    session::CacheWriterLock stuck(cache_dir());
    ASSERT_TRUE(stuck.try_acquire());
    auto asked = std::async(std::launch::async, [&] { return run({"symbol", "parseConfig"}); });
    while (asked.wait_for(std::chrono::milliseconds{1}) != std::future_status::ready) {
        clock.advance(std::chrono::minutes{1});
    }
    const auto r = asked.get();
    EXPECT_EQ(r.exit, Exit::unusable);
    EXPECT_NE(r.err.find("yet: a running ulsp is building it"), std::string::npos) << r.err;
    told_ = &clock_;
}

} // namespace
} // namespace ulsp::test
