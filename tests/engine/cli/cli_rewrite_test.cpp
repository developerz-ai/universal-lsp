// `ulsp sg --rewrite`, in-process: dry run and write, a rewrite that breaks the
// syntax skipped per file, nothing written when a file cannot be replaced, and
// a failure midway reported file by file. And plain `sg` with the relational
// rules a rewrite does not take.
#include "../edit/stopped_calls.hpp"
#include "cli/verbs.hpp"
#include "cli_fixture.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ulsp::test {
namespace {

using cli::Exit;

class CliRewrite : public CliFixture {
protected:
    void SetUp() override { ASSERT_EQ(run({"init"}).exit, Exit::ok); }
};

#if !defined(_WIN32)
// A file whose rewrite would not parse is skipped, the others are written. A
// file that cannot be replaced stops the rewrite before the first write.
TEST_F(CliRewrite, SgRewriteWritesNoFileWhenOneCannotBeReplaced) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root writes to a read-only directory";
    }
    const std::vector<std::string> files{"rw/a.ts", "rw/b.ts", "rw/locked/c.ts"};
    const std::vector<std::string> texts{"f(1);\n", "g(f(2));\n", "f(3);\n"};
    for (std::size_t i = 0; i < files.size(); ++i) {
        spit(repo() / files[i], texts[i]);
    }
    ASSERT_EQ(run({"init", "--no-marker"}).exit, Exit::ok);
    ASSERT_EQ(::chmod((repo() / "rw/locked").c_str(), 0500), 0);
    const std::vector<std::string_view> rewrite{"sg",        "f($X)",      "--lang", "typescript",
                                                "--rewrite", "let y = $X", "rw"};
    auto as_json = rewrite;
    as_json.emplace_back("--json");
    const auto blocked = run(as_json);
    const auto text = run(rewrite);
    ASSERT_EQ(::chmod((repo() / "rw/locked").c_str(), 0700), 0);

    for (std::size_t i = 0; i < files.size(); ++i) {
        EXPECT_EQ(slurp(repo() / files[i]), texts[i]) << files[i];
    }
    EXPECT_EQ(blocked.exit, Exit::internal) << blocked.out << blocked.err;
    const auto doc = blocked.json();
    const auto data = doc.root().require("data");
    EXPECT_EQ(data.require("files").elements().size(), 0U) << blocked.out;
    EXPECT_EQ(data.require("replaced").as_int(), 0);
    ASSERT_EQ(data.require("refused").elements().size(), 2U) << blocked.out;
    const auto refused = data.require("refused").elements();
    EXPECT_EQ(refused[0].require("path").as_string(), "rw/b.ts");
    EXPECT_NE(refused[0].require("reason").as_string().find("parse errors"), std::string::npos);
    EXPECT_EQ(refused[1].require("path").as_string(), "rw/locked/c.ts");
    EXPECT_NE(refused[1].require("reason").as_string().find("fix: "), std::string::npos);
    EXPECT_EQ(text.exit, Exit::internal);
    EXPECT_NE(text.out.find("refused: rw/b.ts"), std::string::npos) << text.out;
    EXPECT_NE(text.out.find("refused: rw/locked/c.ts"), std::string::npos) << text.out;
    EXPECT_NE(text.out.find("nothing was written"), std::string::npos) << text.out;

    // Writable again: only the file that would not parse is left alone.
    EXPECT_EQ(run(rewrite).exit, Exit::verdict_false);
    EXPECT_EQ(slurp(repo() / files[0]), "let y = 1;\n");
    EXPECT_EQ(slurp(repo() / files[1]), texts[1]);
    EXPECT_EQ(slurp(repo() / files[2]), "let y = 3;\n");
}
#endif

TEST_F(CliRewrite, NextOfADryRunWritesWhatItShowed) {
    spit(repo() / "rw/a.ts", "f('a b');\n");
    spit(repo() / "other/b.ts", "f(2);\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto dry = run({"sg", "f($X)", "rw", "--lang", "typescript", "--rewrite", "-g($X, 'it')",
                          "--dry-run", "--json"});
    ASSERT_EQ(dry.exit, Exit::ok) << dry.out << dry.err;
    const auto next = dry.json().root().require("next").elements();
    ASSERT_EQ(next.size(), 1U) << dry.out;
    const auto words = shell_commands(next[0].as_string()).front();
    EXPECT_EQ(slurp(repo() / "rw/a.ts"), "f('a b');\n");
    EXPECT_EQ(run({words.begin() + 1, words.end()}).exit, Exit::ok) << next[0].as_string();
    EXPECT_EQ(slurp(repo() / "rw/a.ts"), "-g('a b', 'it');\n");
    EXPECT_EQ(slurp(repo() / "other/b.ts"), "f(2);\n");
}

// On a disk that cannot swap two files nothing has the name of one for a moment, and a call was
// killed then.
TEST_F(CliRewrite, SgRewriteGivesAFileBackThatHasNoNameFirst) {
    spit(repo() / "rw/a.ts", "f(1);\n");
    spit(repo() / "rw/b.ts", "f(2);\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto dir = repo() / "rw" / staging_name('w', "f(2);\n", "g(2);\n", "b.ts");
    fs::create_directory(dir);
    fs::rename(repo() / "rw/b.ts", dir / "b.ts");
    spit(dir / edit::detail::staged_name, "g(2);\n");
    const std::vector<std::string_view> rewrite{"sg",         "f($X)",     "rw",   "--lang",
                                                "typescript", "--rewrite", "h($X)"};
    auto dry = rewrite;
    dry.emplace_back("--dry-run");
    static_cast<void>(run(dry));
    EXPECT_FALSE(fs::exists(repo() / "rw/b.ts")) << "a dry run writes nothing";
    const auto r = run(rewrite);
    EXPECT_EQ(r.exit, Exit::ok) << r.out << r.err;
    EXPECT_NE(r.out.find("put back: rw/b.ts"), std::string::npos) << r.out;
    EXPECT_EQ(slurp(repo() / "rw/a.ts"), "h(1);\n");
    EXPECT_EQ(slurp(repo() / "rw/b.ts"), "h(2);\n");
    EXPECT_FALSE(fs::exists(dir));
}

// The file is back on the disk whatever becomes of the rewrite, so every answer says it: a script
// reads the JSON alone, and took the change for the rewrite's own, or never heard of it.
TEST_F(CliRewrite, SgRewriteSaysWhatItPutBackWhateverComesOfIt) {
    spit(repo() / "rw/a.ts", "f(1);\n");
    spit(repo() / "rw/b.ts", "f(2);\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto stop_one = [&] {
        const auto dir = repo() / "rw" / staging_name('w', "f(2);\n", "g(2);\n", "b.ts");
        fs::create_directory(dir);
        fs::rename(repo() / "rw/b.ts", dir / "b.ts");
        spit(dir / edit::detail::staged_name, "g(2);\n");
    };
    const auto rewrite = [&](std::string_view template_, std::string_view scope, bool json) {
        stop_one();
        std::vector<std::string_view> args{"sg",        "f($X)",   "--lang", "typescript",
                                           "--rewrite", template_, scope};
        if (json) {
            args.emplace_back("--json");
        }
        const auto r = run(args);
        EXPECT_EQ(slurp(repo() / "rw/b.ts"), "f(2);\n") << "it was put back: " << r.out << r.err;
        EXPECT_NE((json ? r.err : r.out).find("put back: rw/b.ts (a call that was stopped"),
                  std::string::npos)
            << r.out << r.err;
        if (json) {
            const auto doc = r.json();
            const auto back = doc.root().require("data").require("put_back").elements();
            EXPECT_EQ(back.size(), 1U) << r.out;
            EXPECT_EQ(back.front().as_string(), "rw/b.ts") << r.out;
        }
        return r;
    };
    for (const bool json : {false, true}) {
        // Of a file beside it: b.ts is none of those that it changes.
        const auto done = rewrite("h($X)", "rw/a.ts", json);
        EXPECT_EQ(done.exit, Exit::ok) << done.out << done.err;
        EXPECT_EQ(slurp(repo() / "rw/a.ts"), "h(1);\n");
        spit(repo() / "rw/a.ts", "f(1);\n");
        ASSERT_EQ(run({"sync"}).exit, Exit::ok);
        // Refused after it: a scope without a file, and a template with a name of no node.
        const auto scope = rewrite("h($X)", "rw/none", json);
        EXPECT_EQ(scope.exit, Exit::usage) << scope.out << scope.err;
        EXPECT_NE(scope.err.find("rw/none"), std::string::npos) << scope.err;
        const auto name = rewrite("h($Y)", "rw/a.ts", json);
        EXPECT_EQ(name.exit, Exit::usage) << name.out << name.err;
        EXPECT_EQ(slurp(repo() / "rw/a.ts"), "f(1);\n");
    }
    const auto none =
        run({"sg", "f($X)", "--lang", "typescript", "--rewrite", "h($X)", "rw/a.ts", "--json"});
    EXPECT_EQ(none.out.find("put_back"), std::string::npos) << none.out;
}

// `whole`: what was written goes back. Else a.ts cannot, and is named.
TEST_F(CliRewrite, SgRewriteThatFailsMidwayPutsBackWhatItWroteOrNamesIt) {
    const std::vector<std::string> files{"rw/a.ts", "rw/b.ts", "rw/c.ts"};
    for (const auto& file : files) {
        spit(repo() / file, "f(1);\n");
    }
    ASSERT_EQ(run({"init", "--no-marker"}).exit, Exit::ok);
    for (const auto& [whole, json] : {std::pair{true, false}, std::pair{true, true},
                                      std::pair{false, false}, std::pair{false, true}}) {
        for (const auto& file : files) {
            spit(repo() / file, "f(1);\n");
        }
        ASSERT_EQ(run({"sync"}).exit, Exit::ok);
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        const cli::CliEnv env{repo(), cache_env(), in, out, err, clock_};
        std::vector<std::string_view> args{"sg",         "f($X)",     "--lang",
                                           "typescript", "--rewrite", "h($X)"};
        if (json) {
            args.emplace_back("--json");
        }
        const auto parsed = cli::parse(args);
        cli::Session session(parsed, env);
        mcp::StructuralParams params;
        params.pattern = "f($X)";
        params.lang = "typescript";
        params.paths = {"rw"};
        bool stopped = false;
        const auto fault = [&, all = whole](const fs::path& path) {
            stopped = stopped || path.filename() == "b.ts";
            if (path.filename() == "b.ts" || (stopped && !all)) {
                throw core::IoError("test", "cannot replace " + path.filename().string(),
                                    "injected");
            }
        };
        const auto exit = session.emit(cli::sg_rewrite(session, params, "h($X)", fault));
        EXPECT_EQ(exit, Exit::internal);
        EXPECT_EQ(slurp(repo() / files[0]), whole ? "f(1);\n" : "h(1);\n");
        EXPECT_EQ(slurp(repo() / files[1]), "f(1);\n");
        EXPECT_EQ(slurp(repo() / files[2]), "f(1);\n");
        if (!json) {
#if defined(_WIN32)
            const std::string kept = "/old"; // which ReplaceFileW was given to put the old text in
#else
            const std::string kept = "/a.ts";
#endif
            const std::vector<std::string> said =
                whole
                    ? std::vector<std::string>{"refused: rw/b.ts (cannot replace b.ts; fix: "
                                               "injected)\nnothing was written: cannot replace "
                                               "b.ts (fix: injected)\n"}
                    : std::vector<std::string>{
                          "written: rw/a.ts (cannot replace a.ts; a copy is kept in ",
                          kept + ")\nnot written: rw/b.ts\nnot written: rw/c.ts\nstopped half way, "
                                 "and 1 of 3 files could not be put back: cannot replace b.ts "
                                 "(fix: injected)\n"};
            for (const auto& each : said) {
                EXPECT_NE(out.str().find(each), std::string::npos) << out.str();
            }
            continue;
        }
        const auto doc = rpc::JsonDoc::parse(out.str());
        EXPECT_EQ(doc.root().require("status").as_string(), "error");
        const auto data = doc.root().require("data");
        EXPECT_EQ(data.require("replaced").as_int(), whole ? 0 : 1);
        if (whole) {
            EXPECT_TRUE(data.require("files").elements().empty());
            ASSERT_EQ(data.require("refused").elements().size(), 1U);
            EXPECT_EQ(data.require("refused").elements()[0].require("path").as_string(), "rw/b.ts");
            std::vector<std::string> left; // as in 1.6: what a script still has to do
            for (const auto& each : data.require("not_written").elements()) {
                left.emplace_back(each.as_string());
            }
            EXPECT_EQ(left, files);
            continue;
        }
        EXPECT_EQ(data.require("refused").elements().size(), 0U);
        ASSERT_EQ(data.require("files").elements().size(), 1U);
        EXPECT_EQ(data.require("files").elements()[0].as_string(), "rw/a.ts");
        ASSERT_EQ(data.require("not_written").elements().size(), 2U);
        EXPECT_EQ(data.require("not_written").elements()[0].as_string(), "rw/b.ts");
        EXPECT_EQ(data.require("not_written").elements()[1].as_string(), "rw/c.ts");
    }
}

// Of four, the third stops it and the first cannot go back. A script that goes on from
// `not_written` finds there what it did in 1.6: every file without the new text.
TEST_F(CliRewrite, SgRewriteThatFailsMidwayTellsWhatIsLeftAndWhatOfThatItPutBack) {
    for (const std::string file : {"a", "b", "c", "d"}) {
        spit(repo() / ("rw/" + file + ".ts"), "f(1);\n");
    }
    ASSERT_EQ(run({"init", "--no-marker"}).exit, Exit::ok);
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    const cli::CliEnv env{repo(), cache_env(), in, out, err, clock_};
    const std::vector<std::string_view> args{"sg",        "f($X)", "--lang", "typescript",
                                             "--rewrite", "h($X)", "--json"};
    const auto parsed = cli::parse(args);
    cli::Session session(parsed, env);
    mcp::StructuralParams params;
    params.pattern = "f($X)";
    params.lang = "typescript";
    params.paths = {"rw"};
    bool stopped = false;
    const auto fault = [&](const fs::path& path) {
        stopped = stopped || path.filename() == "c.ts";
        if (stopped && path.filename() != "b.ts") {
            throw core::IoError("test", "cannot replace " + path.filename().string(), "injected");
        }
    };
    EXPECT_EQ(session.emit(cli::sg_rewrite(session, params, "h($X)", fault)), Exit::internal);
    const auto doc = rpc::JsonDoc::parse(out.str());
    const auto data = doc.root().require("data");
    const auto paths = [&](std::string_view field) {
        std::vector<std::string> all;
        for (const auto& each : data.require(field).elements()) {
            all.emplace_back(each.as_string());
        }
        return all;
    };
    using Paths = std::vector<std::string>;
    EXPECT_EQ(paths("files"), (Paths{"rw/a.ts"}));
    EXPECT_EQ(paths("not_written"), (Paths{"rw/b.ts", "rw/c.ts", "rw/d.ts"}));
    EXPECT_EQ(paths("restored"), (Paths{"rw/b.ts"}));
    EXPECT_EQ(slurp(repo() / "rw/b.ts"), "f(1);\n");
}

TEST_F(CliRewrite, SgRewriteDryRunThenWrite) {
    const std::string before = slurp(repo() / "src/main.ts");
    const auto dry = run({"sg", "parseConfig($X)", "--lang", "typescript", "--rewrite",
                          "parseConfig($X, true)", "--dry-run"});
    EXPECT_EQ(dry.exit, Exit::ok) << dry.err;
    expect_golden("sg_rewrite_dry_run.txt", dry.out);
    EXPECT_EQ(slurp(repo() / "src/main.ts"), before) << "a dry run writes nothing";

    const std::string test_before = slurp(repo() / "test/config.test.ts");
    EXPECT_EQ(test_before.find(", true)"), std::string::npos) << "a dry run writes nothing";
    EXPECT_EQ(
        run({"sg", "parseConfig($X)", "--lang", "typescript", "--rewrite", "x", "--limit", "1"})
            .exit,
        Exit::usage)
        << "a rewrite is never silently partial";
    EXPECT_EQ(
        run({"sg", "parseConfig($X)", "--lang", "typescript", "--rewrite", "x", ".", "/"}).exit,
        Exit::usage);
    EXPECT_EQ(slurp(repo() / "src/main.ts"), before);
    spit(repo() / "src-old/a.ts", "parseConfig(\"q\");\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto wrote = run({"sg", "parseConfig($X)", "--lang", "typescript", "--rewrite",
                            "parseConfig($X, true)", "src"});
    EXPECT_EQ(wrote.exit, Exit::ok) << wrote.err;
    EXPECT_NE(slurp(repo() / "src/main.ts").find("parseConfig(\"ulsp.toml\", true)"),
              std::string::npos);
    EXPECT_EQ(slurp(repo() / "test/config.test.ts"), test_before) << "outside the path prefix";
    EXPECT_EQ(slurp(repo() / "src-old/a.ts"), "parseConfig(\"q\");\n") << "`src` is not `src-old`";
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);

    const std::string main_before = slurp(repo() / "src/main.ts");
    const auto broken = run({"sg", "log($X)", "--lang", "typescript", "--rewrite", "log($X"});
    EXPECT_EQ(broken.exit, Exit::verdict_false);
    EXPECT_NE(broken.out.find("refused: src/main.ts"), std::string::npos) << broken.out;
    EXPECT_EQ(slurp(repo() / "src/main.ts"), main_before) << "a refused rewrite writes nothing";
    EXPECT_EQ(run({"sg", "log($X)", "--lang", "typescript", "--rewrite", "log($Y)"}).exit,
              Exit::usage);
    EXPECT_EQ(run({"sg", "log($X)", "--lang", "typescript", "--dry-run"}).exit, Exit::usage);
}

TEST_F(CliRewrite, ASearchSaysWhetherTheLimitCutIt) {
    spit(repo() / "rw/a.ts", "f(1);\nf(2);\n");
    spit(repo() / "rw/b.ts", "f(3);\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    for (const std::string limit : {"1", "2", "3", "4"}) {
        const auto r =
            run({"sg", "f($X)", "rw", "--lang", "typescript", "--limit", limit, "--json"});
        const bool cut = std::stoi(limit) < 3;
        EXPECT_EQ(r.json().root().require("data").require("truncated").as_bool(), cut) << r.out;
        EXPECT_EQ(r.out.find("limit reached") != std::string::npos, cut) << r.out;
        const int shown = std::min(std::stoi(limit), 3);
        EXPECT_NE(r.out.find(std::to_string(shown) + (shown == 1 ? " match in " : " matches in ")),
                  std::string::npos)
            << r.out;
    }
    // Out of how many files: not of those it came to before it stopped.
    const auto stopped = run({"sg", "f($X)", "rw", "--lang", "typescript", "--limit", "1"}).out;
    EXPECT_NE(stopped.find("1 match in 1 file (limit reached after 1 of 2 typescript files)"),
              std::string::npos)
        << stopped;
}

// The size an MCP answer is held to is no limit of the command: 700 were asked for.
TEST_F(CliRewrite, ASearchListsAsManyAsItsLimitTakes) {
    std::string text;
    for (int i = 100; i < 800; ++i) {
        text += "wide(" + std::to_string(i) + ");\n";
    }
    spit(repo() / "rw/many.ts", text);
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto r = run({"sg", "wide($X)", "--lang", "typescript", "--limit", "1000", "--json"});
    const auto doc = r.json();
    const auto data = doc.root().require("data");
    EXPECT_FALSE(data.require("truncated").as_bool());
    const auto listed = data.require("text").as_string();
    EXPECT_NE(listed.find("700 matches in 1 of "), std::string::npos) << listed.substr(0, 200);
    EXPECT_NE(listed.find("$X = 100\n"), std::string::npos);
    EXPECT_NE(listed.find("$X = 799\n"), std::string::npos);
    EXPECT_EQ(listed.find("[truncated"), std::string::npos);
}

TEST_F(CliRewrite, SgRelationalRulesKeepWhatTheMcpToolKeeps) {
    spit(repo() / "src/rel.ts", "class Box {\n"
                                "  open() { return relCall(one); }\n"
                                "}\n"
                                "function loose() { return relCall(inner(two)); }\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto search = [&](std::vector<std::string_view> flags) {
        std::vector<std::string_view> args{"sg", "relCall($X)", "--lang", "typescript"};
        args.insert(args.end(), flags.begin(), flags.end());
        return run(args);
    };
    const auto all = search({});
    EXPECT_NE(all.out.find("relCall(one)"), std::string::npos) << all.out;
    EXPECT_NE(all.out.find("relCall(inner(two))"), std::string::npos) << all.out;

    for (const auto& [flag, rule, in_class] :
         std::vector<std::tuple<std::string_view, std::string_view, bool>>{
             {"--inside", "class $C { $$$ }", true},
             {"--not-inside", "class $C { $$$ }", false},
             {"--has", "inner($Y)", false},
             {"--not-has", "inner($Y)", true}}) {
        const auto r = search({flag, rule});
        EXPECT_EQ(r.exit, Exit::ok) << r.err;
        EXPECT_NE(r.out.find("rules: "), std::string::npos) << r.out;
        EXPECT_EQ(r.out.find("relCall(one)") != std::string::npos, in_class) << flag << r.out;
        EXPECT_EQ(r.out.find("relCall(inner(two))") != std::string::npos, !in_class)
            << flag << r.out;
    }
    const auto both = search({"--inside", "class $C { $$$ }", "--has", "inner($Y)"});
    EXPECT_EQ(both.exit, Exit::ok) << both.err;
    EXPECT_EQ(both.out.find("relCall(one)"), std::string::npos) << both.out;
    EXPECT_EQ(both.out.find("relCall(inner(two))"), std::string::npos) << both.out;

    // A rule nothing would apply is refused, never dropped.
    EXPECT_EQ(search({"--inside", ""}).exit, Exit::usage);
    EXPECT_EQ(search({"--inside", "f((("}).exit, Exit::usage);
    EXPECT_EQ(run({"sg", "f(((", "--lang", "typescript"}).exit, Exit::usage);
    EXPECT_EQ(run({"sg", "f($X)", "--lang", "klingon"}).exit, Exit::usage);
    EXPECT_EQ(search({"--inside", "class $C { $$$ }", "--rewrite", "x"}).exit, Exit::usage);
    spit(scratch_.path() / "rel.toml",
         "[rule.a]\nlang = \"typescript\"\npattern = \"relCall($X)\"\n");
    EXPECT_EQ(
        run({"sg", "--rules", (scratch_.path() / "rel.toml").string(), "--has", "inner($Y)"}).exit,
        Exit::usage);
}

} // namespace
} // namespace ulsp::test
