// What somebody new meets in the first minutes: a slip in a name, a command to paste, a
// repository in no language ulsp reads, a cache or a checkout that cannot be written to.
#include "cli_fixture.hpp"

#include <string>
#include <string_view>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace ulsp::test {
namespace {

using cli::Exit;
using Args = std::vector<std::string_view>;

bool has(std::string_view text, std::string_view part) {
    return text.find(part) != std::string_view::npos;
}

/// The `next: ` lines of an answer in text.
std::vector<std::string> next_lines(const std::string& text) {
    constexpr std::string_view label = "next: ";
    std::vector<std::string> out;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        if (line.starts_with(label)) {
            out.push_back(line.substr(label.size()));
        }
    }
    return out;
}

class CliFirstMinutes : public CliFixture {
protected:
    /// Runs a command line an answer printed.
    CliRun follow(const std::string& line) {
        const auto words = shell_commands(line).front();
        return run(Args(words.begin() + 1, words.end()));
    }

    /// The one question again, about the nearest name.
    void expect_meant(const Args& args, std::string_view name) {
        SCOPED_TRACE(std::string(args.front()) + " " + std::string(args[1]));
        auto as_json = args;
        as_json.push_back("--json");
        const auto answer = run(as_json).json();
        const auto nearest = answer.root().require("data").require("nearest").elements();
        ASSERT_FALSE(nearest.empty());
        EXPECT_EQ(nearest.front().require("name").as_string(), name);
        const auto next = answer.root().require("next").elements();
        ASSERT_FALSE(next.empty());
        std::string again(next.front().as_string());
        const auto followed = follow(again);
        EXPECT_NE(followed.exit, Exit::usage) << again << "\n" << followed.err;
        EXPECT_FALSE(has(followed.err + followed.out, "no symbol matches")) << again;
        const auto text = run(args);
        EXPECT_TRUE(has(text.out + text.err, "- function " + std::string(name) + " ("))
            << text.out << text.err;
        const auto flag = again.find(" --json"); // it asks as it was asked
        ASSERT_NE(flag, std::string::npos) << again;
        again.erase(flag, 7);
        EXPECT_TRUE(has(text.out + text.err, again)) << text.out << text.err;
    }
};

TEST_F(CliFirstMinutes, EveryCommandThatTakesANameOffersTheNearest) {
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    expect_meant({"symbol", "open_stroe"}, "open_store");
    expect_meant({"relations", "opn_store", "--limit", "3"}, "open_store");
    expect_meant({"impact", "open_stor"}, "open_store");
    expect_meant({"path", "serv", "open_store"}, "serve");
    expect_meant({"path", "serve", "open_stre"}, "open_store");
    const auto explored = run({"explore", "sevre"});
    EXPECT_EQ(explored.exit, Exit::verdict_false);
    EXPECT_TRUE(has(explored.out, "- function serve (pkg/service.py:")) << explored.out;
}

// `search` finds a slip in a long name by itself; in a short one it finds nothing.
TEST_F(CliFirstMinutes, ASearchThatFindsNothingOffersTheNearest) {
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto text = run({"search", "sevre"});
    EXPECT_EQ(text.exit, Exit::ok);
    EXPECT_TRUE(text.out.starts_with("0 matches for \"sevre\"\nNearest names:\n- function serve ("))
        << text.out;
    const auto found = run({"search", "serve", "--json"}).json();
    EXPECT_FALSE(found.root().require("data").field("nearest").present()) << "it found it";
}

TEST_F(CliFirstMinutes, ANameLikeNothingHereIsNotAskedForAgain) {
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    for (const Args& args : {Args{"symbol", "zzqqxx"}, {"explore", "zzqqxx"}}) {
        const auto r = run(args);
        EXPECT_EQ(r.exit, Exit::verdict_false);
        for (const auto& line : next_lines(r.out)) {
            EXPECT_FALSE(has(line, "zzqqxx")) << line;
        }
        EXPECT_TRUE(has(r.out, "ulsp map")) << r.out;
    }
}

// An answer that MCP shares ends in calls a client makes; a person has a shell.
TEST_F(CliFirstMinutes, WhatAnAnswerOffersNextIsACommandToPaste) {
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto base = (scratch_.path() / "base").string();
    ASSERT_EQ(run({"index", "snapshot", base}).exit, Exit::ok);
    spit(repo() / "pkg/service.py", slurp(repo() / "pkg/service.py") + "\n\ndef more(a, b):\n"
                                                                       "    return serve()\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto root = repo().string();
    const auto elsewhere = scratch_.path();
    std::size_t offered = 0;
    for (const Args& args : {Args{"explore", "open_store"},
                             {"explore", "open_stor"},
                             {"explore", "zzqqxx"},
                             {"map"},
                             {"changes", "--since", base},
                             {"sg", "serve_nothing($X)", "--lang", "python"},
                             {"trace"}}) {
        SCOPED_TRACE(args.front());
        auto there = args; // from outside, the way to the repository goes along
        there.insert(there.end(), {"--root", root});
        const std::string trace = "  File \"pkg/store.py\", line 7, in open_store\n";
        const auto r = run(there, trace, elsewhere);
        EXPECT_FALSE(has(r.out, "next: explore {")) << r.out;
        for (const auto& line : next_lines(r.out)) {
            ++offered;
            EXPECT_TRUE(line.starts_with("ulsp ")) << line;
            const auto words = shell_commands(line).front();
            const auto followed = run(Args(words.begin() + 1, words.end()), "", elsewhere);
            EXPECT_TRUE(followed.exit == Exit::ok || followed.exit == Exit::verdict_false)
                << line << "\n"
                << followed.err;
        }
        there.emplace_back("--json");
        const auto json = run(there, trace, elsewhere).json();
        EXPECT_EQ(json.root().require("next").elements().size(), next_lines(r.out).size());
    }
    EXPECT_GE(offered, 6U);
}

TEST_F(CliFirstMinutes, ARepositoryInNoKnownLanguageIsNamedAsOne) {
    fs::remove_all(repo());
    fs::create_directories(repo());
    const auto empty = run({"init"});
    EXPECT_EQ(empty.exit, Exit::ok);
    EXPECT_TRUE(has(empty.out, "indexed 0 files")) << empty.out;
    EXPECT_TRUE(has(empty.out, "; no file here is in a programming language ulsp reads\n"))
        << empty.out;
    for (const char* name : {"a.zzl", "b.zzl", "c.zzl", "d.qqq", "e.qqq", "f.nnn", "Zzfile"}) {
        spit(repo() / name, "whatever\n");
    }
    const auto r = run({"init"});
    const std::string_view note =
        "no file here is in a programming language ulsp reads (seen: 3 .zzl, 2 .qqq, 1 .nnn, "
        "+1 more kinds)";
    EXPECT_TRUE(has(r.out, note)) << r.out;
    const auto doctor = run({"doctor"});
    EXPECT_EQ(doctor.exit, Exit::ok);
    EXPECT_TRUE(has(doctor.out, "warn  languages: " + std::string(note))) << doctor.out;
    // Settings and documents are read, and hold no code either.
    spit(repo() / "README.md", "# Title\n");
    EXPECT_TRUE(has(run({"init"}).out, note)) << "a heading is no code";
    spit(repo() / "a.py", "def f():\n    pass\n");
    EXPECT_FALSE(has(run({"doctor"}).out, "no file here")) << "one is, and not indexed yet";
    EXPECT_FALSE(has(run({"explore", "f"}).out, "No file here"));
    EXPECT_FALSE(has(run({"init"}).out, "no file here"));
    EXPECT_FALSE(has(run({"doctor"}).out, "no file here"));
}

#if !defined(_WIN32)
class CliUnwritable : public CliFirstMinutes {
protected:
    void SetUp() override {
        if (::geteuid() == 0) {
            GTEST_SKIP() << "root writes everywhere";
        }
    }

    void TearDown() override {
        for (const auto& dir : closed_) { // or nobody can delete it
            fs::permissions(dir, fs::perms::owner_all);
        }
    }

    void close(const fs::path& dir) {
        fs::permissions(dir, fs::perms::owner_read | fs::perms::owner_exec);
        closed_.push_back(dir);
    }

    std::vector<fs::path> closed_;
};

TEST_F(CliUnwritable, ACacheThatCannotBeWrittenIsNamedWithTheFix) {
    fs::create_directories(xdg());
    close(xdg());
    const std::string problem = "cannot create cache directory '" + xdg().string();
    const std::string fix = "make '" + xdg().string() + "' writable, or set XDG_CACHE_HOME";
    for (const Args& args : {Args{"init"}, {"doctor"}}) {
        const auto r = run(args);
        EXPECT_NE(r.exit, Exit::ok) << args.front();
        EXPECT_NE(r.exit, Exit::internal) << args.front();
        EXPECT_TRUE(has(r.out + r.err, problem)) << r.out << r.err;
        EXPECT_TRUE(has(r.out + r.err, fix)) << r.out << r.err;
        EXPECT_FALSE(has(r.out + r.err, "looks like a bug")) << r.err;
    }
    EXPECT_TRUE(has(run({"doctor"}).out, "FAIL  cache: ")) << run({"doctor"}).out;
}

// The index of an image or of an earlier CI step. Nothing in it needs to be written to be asked.
TEST_F(CliUnwritable, AnIndexThatCanOnlyBeReadIsAsked) {
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto wanted = run({"explore", "open_store"});
    ASSERT_EQ(wanted.exit, Exit::ok) << wanted.err;
    fs::remove(xdg() / "ulsp" / ".sweep"); // so one is due
    fs::remove(cache_dir() / "last-used");
    close(cache_dir());
    close(xdg() / "ulsp");
    const auto asked = run({"explore", "open_store"});
    EXPECT_EQ(asked.exit, Exit::ok) << asked.err;
    EXPECT_EQ(asked.out, wanted.out);
    EXPECT_EQ(asked.err, "");
}

TEST_F(CliUnwritable, AReadOnlyCheckoutIsIndexedWithoutAMarker) {
    close(repo());
    const auto r = run({"init"});
    EXPECT_EQ(r.exit, Exit::ok) << r.err;
    EXPECT_TRUE(r.out.starts_with("indexed 10 files, ")) << r.out;
    EXPECT_TRUE(has(r.err, "note: no marker was written")) << r.err;
    EXPECT_TRUE(has(r.err, "'" + fs::canonical(repo()).string() + "' cannot be written to"))
        << r.err;
    EXPECT_FALSE(has(r.err, "looks like a bug")) << r.err;
    EXPECT_FALSE(run({"init", "--json"}).json().root().require("data").require("marker").as_bool());
    EXPECT_EQ(run({"init", "--no-marker"}).err, "") << "asked for";
    const auto sync = run({"sync"});
    EXPECT_EQ(sync.exit, Exit::ok) << sync.err;
    EXPECT_EQ(sync.out, "changed 0 files\n") << "scripts read that line";
    EXPECT_EQ(run({"explore", "open_store"}).exit, Exit::ok);
    const auto strict = run({"status", "--strict"});
    EXPECT_EQ(strict.exit, Exit::verdict_false) << "whoever looks for the marker finds none";
    EXPECT_TRUE(has(strict.out, "cannot be written to")) << strict.out;
    EXPECT_FALSE(has(strict.out, "run `ulsp init`")) << "it would write none either";
}
#endif

// What is read in part leaves the graph without something, and a log is where nobody looks.
TEST_F(CliFirstMinutes, WhatCouldNotBeReadIsSaid) {
    spit(repo() / "tsconfig.json", "{ \"compilerOptions\": ");
    spit(repo() / "a.ts", "export const total = 1;\n");
    const auto said = run({"init"});
    EXPECT_EQ(said.exit, Exit::ok) << said.err;
    EXPECT_NE(said.out.find("note: "), std::string::npos) << said.out;
    EXPECT_NE(said.out.find("tsconfig.json"), std::string::npos) << said.out;
    spit(repo() / "tsconfig.json", "{ \"compilerOptions\": [ ");
    const auto again = run({"sync", "--json"}).json();
    EXPECT_EQ(again.root().require("data").require("problems").elements().size(), 1U);
    spit(repo() / "tsconfig.json", "{}");
    EXPECT_EQ(run({"sync"}).out.find("note: "), std::string::npos);
}

// A key of a file that is no UTF-8 is a name all the same, and a line of JSON is UTF-8.
TEST_F(CliFirstMinutes, AnExportIsTextWhateverIsInTheFiles) {
    spit(repo() / "marked.json", "{\"a\xE2\x82z\": 1}\n");
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto r = run({"export", "--jsonl", "-"});
    EXPECT_NE(r.out.find("\"name\":\"a\xEF\xBF\xBDz\""), std::string::npos) << r.out;
    std::istringstream lines(r.out);
    for (std::string line; std::getline(lines, line);) {
        EXPECT_NO_THROW(static_cast<void>(rpc::JsonDoc::parse(line))) << line;
    }
}

#if !defined(_WIN32)
// What a container wrote into the checkout as another user, a disk with a bad sector: `init` said
// how many files it had, that the index is fresh, and nothing of the directory it had not read.
TEST_F(CliFirstMinutes, ADirectoryThatCannotBeReadIsNamed) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root reads every directory";
    }
    const auto shut = repo() / "shut";
    fs::create_directories(shut);
    spit(shut / "till.ts", "export function till() {}\n");
    fs::permissions(shut, fs::perms::none);
    const auto text = run({"init"});
    const auto json = run({"sync", "--json"});
    const auto status = run({"status"});
    const auto relations = run({"relations", "parseConfig"});
    const auto told = run({"relations", "parseConfig", "--json"});
    const auto affected = run({"affected", "src/config.ts"});
    fs::permissions(shut, fs::perms::owner_all);
    EXPECT_EQ(text.exit, Exit::ok);
    EXPECT_TRUE(has(text.out, "note: shut/: cannot open directory 'shut/'")) << text.out;
    const auto problems = json.json().root().require("data").require("problems").elements();
    ASSERT_EQ(problems.size(), 1U) << json.out;
    EXPECT_TRUE(has(problems.front().as_string(), "'shut/'")) << json.out;
    EXPECT_TRUE(has(status.out, "note: shut/: cannot open directory 'shut/'")) << status.out;
    const std::string note = "note: 1 path could not be read: shut/ (`ulsp status` says why)\n";
    EXPECT_TRUE(relations.out.ends_with(note)) << relations.out;
    // A script reads the summary, and took a list that lacks callers for all there are.
    EXPECT_TRUE(told.json().root().require("summary").as_string().ends_with(
        "; 1 path could not be read: shut/ (`ulsp status` says why)"))
        << told.out;
    EXPECT_EQ(affected.exit, Exit::verdict_false) << "a test in there is not listed";
    EXPECT_TRUE(has(affected.err, note)) << affected.err;
}
#endif

} // namespace
} // namespace ulsp::test
