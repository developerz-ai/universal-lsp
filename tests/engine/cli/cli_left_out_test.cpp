// "Nothing calls it" is only true of what is indexed. So source git tracks is indexed
// whatever its directory is called, and what ulsp still leaves out by itself is named by
// every command that could mislead: how much, where, and the line that brings it back.
#include "../workspace/git_index_writer.hpp"
#include "cli_fixture.hpp"

namespace ulsp::test {
namespace {

using cli::Exit;

class CliLeftOut : public CliFixture {
protected:
    /// `src/a.ts` exports `helper`; `caller` calls it.
    void repository(const std::string& caller, const std::string& import) {
        fs::remove_all(repo());
        fs::create_directories(repo() / "src");
        fs::create_directories((repo() / caller).parent_path());
        spit(repo() / "src/a.ts", "export function helper(n: number) {\n  return n;\n}\n");
        spit(repo() / caller, "import { helper } from '" + import +
                                  "';\nexport function run() {\n  return helper(1);\n}\n");
        write_git_index(repo(), {"src/a.ts", caller});
    }

    rpc::JsonDoc json(std::vector<std::string_view> args, Exit exit = Exit::ok) {
        args.push_back("--json");
        const auto r = run(args);
        EXPECT_EQ(r.exit, exit) << r.out << r.err;
        return r.json();
    }

    static std::int64_t source_in(const rpc::JsonDoc& answer) {
        return answer.root().require("data").require("index").require("left_out_source").as_int();
    }
};

// A sheet has a rule for each state of a class: a row each would hide the code behind them.
TEST_F(CliLeftOut, MapUnreferencedListsTheCodeBeforeTheSheets) {
    spit(repo() / "a/look.css", ".old-card { color: red }\n.old-card:hover { color: blue }\n");
    spit(repo() / "b/wide.css", "@media print { .old-card { margin: 0 } }\n.gone { margin: 0 }\n");
    spit(repo() / "pkg/unused.py", "def helper():\n    return 1\n");
    spit(repo() / "shop/tests.py", "import unittest\n\n\nclass TillCase(unittest.TestCase):\n"
                                   "    def test_sum(self):\n        assert 1\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto r = run({"map", "--mode", "unreferenced"});
    const auto helper = r.out.find("- function helper (pkg/unused.py:1)");
    const auto card = r.out.find("- class old-card (a/look.css:1)");
    ASSERT_NE(helper, std::string::npos) << r.out;
    ASSERT_NE(card, std::string::npos) << r.out;
    EXPECT_LT(helper, card);
    const auto line = r.out.substr(card, r.out.find('\n', card) - card);
    EXPECT_TRUE(line.ends_with(", and 2 more rules")) << line;
    EXPECT_EQ(r.out.find("- class old-card", card + 1), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("- class gone (b/wide.css:2)"), std::string::npos) << r.out;
    EXPECT_EQ(r.out.find("tests.py"), std::string::npos) << r.out;
}

TEST_F(CliLeftOut, ACallerInADirectoryNamedDepsIsFound) {
    repository("src/deps/b.ts", "../a");
    const auto init = run({"init"});
    EXPECT_TRUE(init.out.starts_with("indexed 2 files")) << init.out;
    EXPECT_EQ(init.out.find("left out"), std::string::npos) << init.out;

    const auto relations = json({"relations", "helper"});
    const auto callers = relations.root().require("data").require("callers").elements();
    ASSERT_EQ(callers.size(), 1U);
    EXPECT_EQ(callers[0].require("path").as_string(), "src/deps/b.ts");
    EXPECT_EQ(source_in(relations), 0);
    EXPECT_EQ(run({"relations", "helper"}).out.find("note:"), std::string::npos);
}

TEST_F(CliLeftOut, AZeroSaysHowMuchSourceItIsNotAbout) {
    repository("node_modules/b.ts", "../src/a");
    const auto init = run({"init"});
    EXPECT_TRUE(init.out.ends_with(
        "\nleft out of the index (a line under [index] in ulsp.toml brings one back):\n"
        "  node_modules/ (1 tracked file, 1 source): exclude = [\"!/node_modules/\"]\n"))
        << init.out;

    const auto relations = run({"relations", "helper"});
    EXPECT_NE(relations.out.find("incoming (0)"), std::string::npos) << relations.out;
    EXPECT_NE(relations.out.find("unexplained: none found in the indexed files\n"),
              std::string::npos)
        << relations.out;
    EXPECT_TRUE(
        relations.out.ends_with("note: 1 source file git tracks is not indexed: node_modules/ "
                                "(`ulsp status` says why)\n"))
        << relations.out;
    EXPECT_EQ(relations.out.find("git tracks"), relations.out.rfind("git tracks"))
        << "said once: " << relations.out;
    const auto status = run({"status"});
    EXPECT_NE(status.out.find("  node_modules/ (1 tracked file, 1 source): exclude = "),
              std::string::npos)
        << status.out;
    EXPECT_EQ(status.out.find("note:"), std::string::npos) << "said once: " << status.out;
    const auto explore = run({"explore", "helper"});
    EXPECT_NE(explore.out.find(" · 1 tracked source files left out, see status\n"),
              std::string::npos)
        << explore.out;

    const auto answer = json({"status"});
    const auto row =
        answer.root().require("data").require("index").require("left_out").elements()[0];
    EXPECT_EQ(row.require("path").as_string(), "node_modules/");
    EXPECT_EQ(row.require("by").as_string(), "name");
    EXPECT_EQ(row.require("tracked").as_int(), 1);
    EXPECT_EQ(row.require("source").as_int(), 1);
    EXPECT_EQ(row.require("bring_back").as_string(), "!/node_modules/");
}

// A name that is only in what was left out: every command that finds no symbol says where it
// did not look, `symbol` and `search` under the answer, the others in the failure.
TEST_F(CliLeftOut, ANameThatIsNotFoundMayBeInWhatIsLeftOut) {
    repository("node_modules/b.ts", "../src/a");
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const std::string note = "1 source file git tracks is not indexed: node_modules/ "
                             "(`ulsp status` says why)";
    for (const std::vector<std::string_view>& args :
         {std::vector<std::string_view>{"impact", "run"},
          {"relations", "run"},
          {"path", "run", "helper"},
          {"path", "helper", "run"}}) {
        const auto r = run(args);
        EXPECT_EQ(r.exit, Exit::verdict_false) << args.front();
        EXPECT_NE(r.err.find("no symbol matches \"run\"; " + note), std::string::npos)
            << args.front() << ": " << r.err;
    }
    EXPECT_NE(run({"symbol", "run"}).out.find("note: " + note), std::string::npos);
    EXPECT_NE(run({"search", "run"}).out.find("note: " + note), std::string::npos);
    const auto answer = json({"impact", "run"}, Exit::verdict_false);
    EXPECT_NE(answer.root().require("summary").as_string().find(note), std::string_view::npos);
    // Found: the blast radius is not the place to doubt the name.
    EXPECT_EQ(run({"impact", "helper"}).err.find("not indexed"), std::string::npos);
}

TEST_F(CliLeftOut, ANameThatIsNotFoundMayBeInAFileThatChangedSince) {
    repository("src/b.ts", "./a");
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto whole = run({"impact", "added"});
    EXPECT_NE(whole.err.find("no symbol matches \"added\" ("), std::string::npos)
        << "an index that has everything adds nothing: " << whole.err;
    // More than a question takes in at once; no word of it leads to one of them.
    for (int i = 0; i < 300; ++i) {
        spit(repo() / ("src/more" + std::to_string(i) + ".ts"), "export function other() {}\n");
    }
    const auto r = run({"impact", "added"});
    EXPECT_EQ(r.exit, Exit::verdict_false);
    EXPECT_NE(r.err.find("no symbol matches \"added\"; 300 files changed on disk since the last "
                         "sync (run `ulsp sync`)"),
              std::string::npos)
        << r.err;
    spit(repo() / "src/c.ts", "export function added() {}\n");
    EXPECT_EQ(run({"impact", "added"}).exit, Exit::ok) << "one of them has the word";
}

// A program reads `summary` and `status`: "0 callers" of an index that lacks files says so there.
TEST_F(CliLeftOut, WhatIsAnsweredFromAnIndexThatLacksFilesSaysSoInItsSummary) {
    repository("src/b.ts", "./a");
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const std::string note = "300 files changed on disk since the last sync (run `ulsp sync`)";
    const std::vector<std::vector<std::string_view>> questions{{"search", "helper"},
                                                               {"symbol", "helper"},
                                                               {"relations", "helper"},
                                                               {"impact", "helper"},
                                                               {"cycles"},
                                                               {"explore", "helper"},
                                                               {"map"}};
    const auto summary = [&](std::vector<std::string_view> question) {
        question.push_back("--json");
        return std::string(run(question).json().root().require("summary").as_string());
    };
    for (const auto& question : questions) {
        EXPECT_EQ(summary(question).find("changed on disk"), std::string::npos);
    }
    // More than a question takes in at once; no word of it leads to one of them.
    for (int i = 0; i < 300; ++i) {
        spit(repo() / ("src/more" + std::to_string(i) + ".ts"), "export function other() {}\n");
    }
    for (const auto& question : questions) {
        EXPECT_NE(summary(question).find(note), std::string::npos)
            << question.front() << ": " << summary(question);
    }
    EXPECT_EQ(run({"explore", "helper"}).out.find("status: partial\n"), 0U);
}

TEST_F(CliLeftOut, TheLineItGivesBringsTheCallerBack) {
    repository("node_modules/b.ts", "../src/a");
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    spit(repo() / "ulsp.toml", "[index]\nexclude = [\"!/node_modules/\"]\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto relations = json({"relations", "helper"});
    EXPECT_EQ(relations.root().require("data").require("callers").elements().size(), 1U);
    EXPECT_EQ(source_in(relations), 0);

    spit(repo() / "ulsp.toml", "[index]\nexclude = [\"/node_modules/\"]\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    EXPECT_EQ(source_in(json({"relations", "helper"})), 0) << "the user said so: no news";
}

// A stylesheet or a licence calls nothing: it is listed, and no answer is worth less for it.
TEST_F(CliLeftOut, WhatCannotHoldACallerIsListedAndNoMore) {
    repository("src/b.ts", "./a");
    fs::create_directories(repo() / "node_modules");
    spit(repo() / "node_modules/theme.css", "a { color: red }\n");
    spit(repo() / "node_modules/data.json", "{\"helper\": 1}\n");
    write_git_index(repo(),
                    {"src/a.ts", "src/b.ts", "node_modules/data.json", "node_modules/theme.css"});
    EXPECT_NE(run({"init"}).out.find("  node_modules/ (2 tracked files, none source): "),
              std::string::npos);
    EXPECT_EQ(run({"relations", "helper"}).out.find("note:"), std::string::npos);
    EXPECT_NE(run({"doctor"}).out.find("ok    left out: no source file that git tracks\n"),
              std::string::npos);
}

TEST_F(CliLeftOut, DoctorSaysWhatIsLeftOutAndHowToIndexIt) {
    repository("node_modules/b.ts", "../src/a");
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto doctor = run({"doctor"});
    EXPECT_EQ(doctor.exit, Exit::ok) << "worth knowing, not broken";
    EXPECT_NE(doctor.out.find(
                  "warn  left out: 1 source file git tracks is not indexed: node_modules/\n"
                  "      fix: under [index] in ulsp.toml, exclude = [\"!/node_modules/\"] "
                  "indexes node_modules/; without the \"!\" it stays out and this row goes\n"),
              std::string::npos)
        << doctor.out;
}

// The daemon always read it: the same repository had two indexes.
TEST_F(CliLeftOut, TheUsersOwnGitignoreHidesWhatGitDoesNotTrack) {
    repository("src/b.ts", "./a");
    spit(repo() / "scratch.local.ts", "export const x = 1;\n");
    fs::create_directories(home());
    spit(home() / ".gitconfig", "[core]\n\texcludesFile = ~/ignored\n");
    spit(home() / "ignored", "*.local.ts\nb.ts\n");
    const auto init = run({"init"});
    EXPECT_TRUE(init.out.starts_with("indexed 2 files")) << "src/b.ts is tracked: " << init.out;
}

TEST_F(CliLeftOut, AnIndexThatCannotBeReadIsSaid) {
    repository("src/deps/b.ts", "../a");
    spit(repo() / ".git/index", "DIRCgarbage");
    const auto init = run({"init"});
    EXPECT_NE(init.out.find("  .git/index was not read, so names alone decide: "),
              std::string::npos)
        << init.out;
    const auto answer = json({"status"});
    EXPECT_FALSE(answer.root()
                     .require("data")
                     .require("index")
                     .require("git_index_problem")
                     .as_string()
                     .empty());
    EXPECT_NE(run({"doctor"}).out.find("warn  git index: not read"), std::string::npos);
}

} // namespace
} // namespace ulsp::test
