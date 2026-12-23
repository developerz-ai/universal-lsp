// Who has to act, by exit code: 2 the caller (the command line, a file it names, the
// environment), 3 whoever keeps the repository (ulsp.toml, .git, the index), 4 us. A
// script that runs `ulsp sync` on 3 must not loop on a mistake of its own.
#include "../core/umask.hpp"
#include "cli_fixture.hpp"

#include <cstdlib>
#include <streambuf>

namespace ulsp::test {
namespace {

using cli::Exit;

struct Case {
    std::string what;
    std::vector<std::string> args;
    std::string in = {};
};

class CliExit : public CliFixture {
protected:
    void SetUp() override { ASSERT_EQ(run({"init"}).exit, Exit::ok); }

    std::string scratch(const char* name) const { return (scratch_.path() / name).string(); }

    void expect(Exit exit, const std::vector<Case>& cases) {
        for (const Case& c : cases) {
            const auto r = run({c.args.begin(), c.args.end()}, c.in);
            EXPECT_EQ(r.exit, exit) << c.what << ": " << r.out << r.err;
            EXPECT_NE(r.err, "") << c.what;
        }
    }
};

TEST_F(CliExit, WhatTheCallerGaveIsTwo) {
    // An export refuses a directory that a shared group may write.
    const UmaskScope not_shared(0022);
    spit(scratch("rules.toml"), "[rule.x\n");
    spit(scratch("taken/old"), "x");
    expect(Exit::usage,
           {{"a repository that is no directory", {"status", "--root", scratch("nope")}},
            {"a rules file that does not parse", {"sg", "--rules", scratch("rules.toml")}},
            {"a rules file that is not there", {"sg", "--rules", scratch("nope.toml")}},
            {"a diff that is none", {"impact", "--diff", "-"}, "src/main.ts\n"},
            {"a log that is none", {"ingest-cochange"}, "src/main.ts\n"},
            {"a baseline that is none", {"changes", "--since", scratch("taken")}},
            {"a base that is none", {"sync", "--base", scratch("taken")}},
            {"a snapshot over files", {"index", "snapshot", scratch("taken")}},
            {"an export over a file", {"export", "--jsonl", scratch("taken/old")}},
            {"a database over a file", {"export", "--sqlite", scratch("taken/old")}}});
    EXPECT_EQ(slurp(scratch("taken/old")), "x");
}

// Not ignored in silence: whoever wrote the flag believes it did something.
TEST_F(CliExit, ARulesFileTakesNoFlagOfASearch) {
    spit(scratch("rules.toml"), "[rule.x]\nlang = \"go\"\npattern = \"noSuchCall($X)\"\n");
    const std::vector<std::string> rules{"sg", "--rules", scratch("rules.toml")};
    EXPECT_EQ(run({rules.begin(), rules.end()}).exit, Exit::ok);
    for (const std::vector<std::string>& extra : {std::vector<std::string>{"log($X)"},
                                                  {"--lang", "go"},
                                                  {"--limit", "1"},
                                                  {"--dry-run"},
                                                  {"--rewrite", "x"},
                                                  {"--inside", "f($X)"}}) {
        auto args = rules;
        args.insert(args.end(), extra.begin(), extra.end());
        expect(Exit::usage, {{extra.front(), args}});
    }
}

#ifndef _WIN32
TEST_F(CliExit, AVariableThatDoesNotParseIsTwo) {
    for (const char* name : {"ULSP_MAX_THREADS", "ULSP_CACHE_TTL"}) {
        ASSERT_EQ(::setenv(name, "nonsense", 1), 0);
        const auto r = run({"status"});
        ASSERT_EQ(::unsetenv(name), 0);
        EXPECT_EQ(r.exit, Exit::usage) << name;
        EXPECT_NE(r.err.find(name), std::string::npos) << r.err;
    }
}
#endif

/// A full disk: what is written is gone when it is flushed, or at once.
class FullDisk : public std::streambuf {
public:
    explicit FullDisk(bool buffered) : buffered_(buffered) {}

protected:
    int_type overflow(int_type c) override { return buffered_ ? c : traits_type::eof(); }

    int sync() override { return -1; }

private:
    bool buffered_;
};

TEST_F(CliExit, AnAnswerThatCannotBeWrittenIsFour) {
    for (const bool buffered : {true, false}) {
        for (const std::vector<std::string_view>& args :
             {std::vector<std::string_view>{"affected", "src/config.ts"},
              {"status", "--json"},
              {"export", "--jsonl", "-"},
              {"symbol", "no_such_symbol"},
              {"--version"},
              {"help"}}) {
            FullDisk disk(buffered);
            std::istringstream in;
            std::ostream out(&disk);
            std::ostringstream err;
            const cli::CliEnv env{repo(), cache_env(), in, out, err, clock_, {}, {home(), {}}};
            EXPECT_EQ(cli::run(args, env), Exit::internal) << args.front();
            EXPECT_NE(err.str().find("could not be written to stdout"), std::string::npos)
                << args.front() << err.str();
        }
    }
}

// `next` is for a program to run (next_commands.hpp holds each one to that in every test
// of a command); what needs a person to fill in is the summary's.
TEST_F(CliExit, NextIsRunAsItIs) {
    spit(repo() / "pkg/two words.py", "def two():\n    return 2\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto blame = run({"ingest-blame", "pkg/two words.py", "--json"});
    EXPECT_EQ(blame.exit, Exit::verdict_false);
    EXPECT_NE(blame.out.find("git blame --line-porcelain -- 'pkg/two words.py' | "
                             "ulsp ingest-blame -- 'pkg/two words.py'"),
              std::string::npos)
        << blame.out;
    const auto snapshot = run({"index", "snapshot", scratch("before"), "--json"});
    EXPECT_TRUE(snapshot.json().root().require("next").elements().empty()) << snapshot.out;
    EXPECT_NE(snapshot.out.find("`ulsp sync --base "), std::string::npos) << snapshot.out;
}

TEST_F(CliExit, ARepositoryThatIsNotReadyIsThree) {
    expect(Exit::unusable, {{"no layers in ulsp.toml", {"check-layers"}}});
    spit(repo() / "src/late.ts", "export const late = 1;\n");
    expect(Exit::unusable, {{"a gate over a stale index", {"check-docs"}}});
    spit(repo() / "ulsp.toml", "[wach]\n");
    expect(Exit::unusable, {{"a wrong ulsp.toml", {"sync"}}});
    fs::remove(repo() / "ulsp.toml");
    // What it pins was never installed here.
    spit(repo() / "ulsp.lock", "version = 2\n\n[plugin.toy]\ngit = \"https://example.com/o/toy\"\n"
                               "ref = \"v1\"\ncommit = \"" +
                                   std::string(40, 'c') +
                                   "\"\ncontent = \"sha256:" + std::string(64, 'd') + "\"\n");
    expect(Exit::unusable, {{"a plugin that is not installed", {"sync"}}});
    fs::remove(repo() / "ulsp.lock");
    fs::remove_all(cache_dir());
    expect(Exit::unusable, {{"no index", {"search", "x"}}});
}

// What asks at once after `init` must be answered: "no index, run `ulsp init`" would send
// a script round and round.
TEST_F(CliExit, ADirectoryWithNothingToIndexHasAnIndexOfNoFiles) {
    const fs::path empty = scratch("empty");
    const fs::path pictures = scratch("pictures");
    fs::create_directories(empty);
    spit(pictures / "a.png", std::string("\x89PNG\0\0", 6));
    for (const fs::path& dir : {empty, pictures}) {
        const std::string at = dir.string();
        ASSERT_EQ(run({"init", at}).exit, Exit::ok);
        const auto status = run({"status", at});
        EXPECT_EQ(status.exit, Exit::ok) << status.err;
        EXPECT_NE(status.out.find("index fresh: 0 files, 0 symbols"), std::string::npos)
            << status.out;
        EXPECT_EQ(run({"search", "x", "--root", at}).exit, Exit::ok);
        spit(dir / "a.py", "def x():\n    pass\n");
        EXPECT_EQ(run({"sync", at}).out, "changed 1 files\n"); // that text is a promise
        EXPECT_EQ(run({"symbol", "x", "--root", at}).exit, Exit::ok);
    }
}

} // namespace
} // namespace ulsp::test
