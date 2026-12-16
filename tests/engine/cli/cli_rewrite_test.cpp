// `ulsp sg --rewrite`, in-process: dry run and write, a rewrite that breaks the
// syntax skipped per file, nothing written when a file cannot be replaced, and
// a failure midway reported file by file. And plain `sg` with the relational
// rules a rewrite does not take.
#include "cli/verbs.hpp"
#include "cli_fixture.hpp"

#include <string_view>
#include <tuple>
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
    EXPECT_EQ(data.require("refused").elements()[0].as_string(), "rw/b.ts");
    EXPECT_EQ(data.require("refused").elements()[1].as_string(), "rw/locked/c.ts");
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

TEST_F(CliRewrite, SgRewriteThatFailsMidwayNamesWhatItWrote) {
    const std::vector<std::string> files{"rw/a.ts", "rw/b.ts", "rw/c.ts"};
    for (const auto& file : files) {
        spit(repo() / file, "f(1);\n");
    }
    ASSERT_EQ(run({"init", "--no-marker"}).exit, Exit::ok);
    for (const bool json : {false, true}) {
        for (const auto& file : files) {
            spit(repo() / file, "f(1);\n");
        }
        ASSERT_EQ(run({"sync"}).exit, Exit::ok);
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        const cli::CliEnv env{repo(), cache_env(), in, out, err, clock_};
        cli::Parsed parsed;
        if (json) {
            parsed.flags["--json"] = "";
        }
        cli::Session session(parsed, env, std::nullopt);
        mcp::StructuralParams params;
        params.pattern = "f($X)";
        params.lang = "typescript";
        params.paths = {"rw"};
        const auto exit =
            session.emit(cli::sg_rewrite(session, params, "h($X)", [](const fs::path& path) {
                if (path.filename() == "b.ts") {
                    throw core::IoError("test", "cannot replace b.ts", "injected");
                }
            }));
        EXPECT_EQ(exit, Exit::internal);
        EXPECT_EQ(slurp(repo() / files[0]), "h(1);\n");
        EXPECT_EQ(slurp(repo() / files[1]), "f(1);\n");
        EXPECT_EQ(slurp(repo() / files[2]), "f(1);\n");
        if (!json) {
            EXPECT_NE(out.str().find("written: rw/a.ts\nnot written: rw/b.ts\n"
                                     "not written: rw/c.ts\nwrote 1 of 3 files, then cannot "
                                     "replace b.ts (fix: injected)\n"),
                      std::string::npos)
                << out.str();
            continue;
        }
        const auto doc = rpc::JsonDoc::parse(out.str());
        EXPECT_EQ(doc.root().require("status").as_string(), "error");
        const auto data = doc.root().require("data");
        EXPECT_EQ(data.require("replaced").as_int(), 1);
        EXPECT_EQ(data.require("refused").elements().size(), 0U);
        ASSERT_EQ(data.require("files").elements().size(), 1U);
        EXPECT_EQ(data.require("files").elements()[0].as_string(), "rw/a.ts");
        ASSERT_EQ(data.require("not_written").elements().size(), 2U);
        EXPECT_EQ(data.require("not_written").elements()[0].as_string(), "rw/b.ts");
        EXPECT_EQ(data.require("not_written").elements()[1].as_string(), "rw/c.ts");
    }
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
