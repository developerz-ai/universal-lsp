// Which repository a command is about when nobody names one: the one the directory it was
// started in belongs to, never a second index of a part of it.
#include "../workspace/git_repository.hpp"
#include "cli_fixture.hpp"
#include "engine/cache/marker.hpp"
#include "engine/cache/workspace_root.hpp"

namespace ulsp::test {
namespace {

using cli::Exit;

class CliRoot : public CliFixture {
protected:
    void SetUp() override { const GitRepository made(repo() / ".git", std::string(40, 'a')); }

    fs::path sub() const { return repo() / "src"; }

    // canonical(): Windows can hand the temp dir out as an 8.3 short name.
    static std::string real(const fs::path& dir) { return fs::canonical(dir).string(); }

    static bool indexed(const fs::path& dir) { return fs::exists(cache::marker_path(dir)); }

    /// `data.index.root` of `search parseConfig` asked in `cwd`.
    std::string root_asked_in(const fs::path& cwd) {
        const auto r = run({"search", "parseConfig", "--json"}, {}, cwd);
        EXPECT_NE(r.exit, Exit::unusable) << r.out;
        const auto doc = r.json();
        const auto index = doc.root().require("data").field("index");
        return index.present() ? std::string(index.require("root").as_string()) : r.out;
    }
};

TEST_F(CliRoot, ASubdirectoryAsksTheIndexAboveIt) {
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto at_root = run({"search", "parseConfig"});
    EXPECT_EQ(at_root.err, "");
    const auto below = run({"search", "parseConfig"}, {}, sub());
    EXPECT_EQ(below.exit, Exit::ok) << below.err;
    EXPECT_EQ(below.out, at_root.out);
    EXPECT_NE(below.err.find("note: the workspace is " + real(repo()) + ","), std::string::npos)
        << below.err;
    EXPECT_EQ(root_asked_in(sub()), real(repo()));
    EXPECT_EQ(run({"search", "parseConfig", "--json"}, {}, sub()).err, "");
    EXPECT_FALSE(indexed(sub()));
}

TEST_F(CliRoot, AFileIsStillNamedFromWhereTheCommandRuns) {
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto named = run({"affected", "src/config.ts"});
    ASSERT_NE(named.out, "") << named.err;
    EXPECT_EQ(run({"affected", "config.ts"}, {}, sub()).out, named.out);
}

// `sg` and `map` too. A root with a `src/` of its own answered for the one below: a
// rewrite changed files nobody named.
TEST_F(CliRoot, APathOperandIsReadFromWhereTheCommandRuns) {
    const std::string text = "def cost(x):\n    return x\n\n\nprint(cost(1))\n";
    const fs::path api = repo() / "services/api";
    for (const fs::path& dir : {repo() / "src", repo() / "srcfoo", api / "src"}) {
        spit(dir / "handler.py", text);
    }
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto files_of = [&](std::vector<std::string_view> args, const fs::path& cwd) {
        const auto r = run(std::move(args), {}, cwd);
        EXPECT_EQ(r.exit, Exit::ok) << r.err;
        std::vector<std::string> out;
        for (const std::string dir : {"services/api/src", "src", "srcfoo"}) {
            if (r.out.find("\n" + dir + "/") != std::string::npos) {
                out.push_back(dir);
            }
        }
        return out;
    };
    using Dirs = std::vector<std::string>;
    for (const std::string_view path : {"src/", "./src", "../api/src", "src/handler.py", "."}) {
        EXPECT_EQ(files_of({"sg", "cost($X)", "--lang", "python", path}, api),
                  Dirs{"services/api/src"})
            << path;
        EXPECT_EQ(files_of({"map", "--mode", "file_tree", path}, api), Dirs{"services/api/src"})
            << path;
    }
    for (const std::string_view path : {"src/", "./src/", "src"}) {
        EXPECT_EQ(files_of({"sg", "cost($X)", "--lang", "python", path}, repo()), Dirs{"src"})
            << path;
    }
    const auto ranked = run({"map", "src"}, {}, api);
    EXPECT_NE(ranked.out.find("PageRank around the focus"), std::string::npos) << ranked.out;

    const std::vector<std::string_view> rewrite{"sg",        "cost($X)",    "--lang", "python",
                                                "--rewrite", "cost($X, 1)", "src"};
    auto dry = rewrite;
    dry.insert(dry.end(), {"--dry-run", "--json"});
    const auto shown = run(dry, {}, api);
    EXPECT_EQ(run(rewrite, {}, api).exit, Exit::ok);
    EXPECT_NE(slurp(api / "src/handler.py").find("cost(1, 1)"), std::string::npos);
    EXPECT_EQ(slurp(repo() / "src/handler.py"), text);
    // What a dry run says to run next does the same from anywhere.
    spit(api / "src/handler.py", text);
    const auto doc = shown.json();
    const auto next = doc.root().require("next").elements();
    ASSERT_EQ(next.size(), 1U) << shown.out;
    const auto words = shell_commands(next[0].as_string()).front();
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    EXPECT_EQ(run({words.begin() + 1, words.end()}).exit, Exit::ok) << next[0].as_string();
    EXPECT_NE(slurp(api / "src/handler.py").find("cost(1, 1)"), std::string::npos);
    EXPECT_EQ(slurp(repo() / "src/handler.py"), text);
}

TEST_F(CliRoot, APathWithNothingIndexedIsAWrongCommandLine) {
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    for (const std::vector<std::string_view>& args :
         {std::vector<std::string_view>{"sg", "log($X)", "--lang", "typescript", "src/"},
          {"sg", "log($X)", "--lang", "typescript", "--rewrite", "x($X)", "--dry-run", "src/"},
          {"map", "src/"},
          {"map", "--mode", "file_tree", "src/"},
          {"map", "--mode", "unreferenced", "src/"}}) {
        EXPECT_EQ(run(args).exit, Exit::ok) << args[0];
        const auto wrong = run(args, {}, sub()); // src/src
        EXPECT_EQ(wrong.exit, Exit::usage) << args[0] << wrong.out;
        EXPECT_NE(wrong.err.find("src/src"), std::string::npos) << wrong.err;
        auto outside = args;
        outside.back() = "..";
        EXPECT_EQ(run(outside).exit, Exit::usage) << args[0];
    }
    // A repo map is also ranked around a symbol, whatever the directory.
    EXPECT_EQ(run({"map", "parseConfig"}, {}, sub()).exit, Exit::ok);
    EXPECT_EQ(run({"map", "noSuchThing"}).exit, Exit::usage);
}

TEST_F(CliRoot, WithoutAnIndexTheTopOfTheRepositoryIsTheOneToMake) {
    const auto none = run({"search", "parseConfig"}, {}, sub());
    EXPECT_EQ(none.exit, Exit::unusable);
    EXPECT_NE(none.err.find("no index for " + real(repo())), std::string::npos) << none.err;
    const auto made = run({"init"}, {}, sub());
    ASSERT_EQ(made.exit, Exit::ok) << made.err;
    EXPECT_NE(made.err.find("note: the workspace is " + real(repo()) +
                            ", the top of this repository; `ulsp init .` indexes this directory "
                            "alone"),
              std::string::npos)
        << made.err;
    EXPECT_TRUE(indexed(repo()));
    EXPECT_FALSE(indexed(sub()));
}

TEST_F(CliRoot, ADirectoryWithAnIndexOfItsOwnIsAsked) {
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    ASSERT_EQ(run({"init", "."}, {}, sub()).exit, Exit::ok);
    EXPECT_TRUE(indexed(sub()));
    fs::create_directories(sub() / "deep");
    EXPECT_EQ(root_asked_in(sub() / "deep"), real(sub()));
    EXPECT_EQ(root_asked_in(repo()), real(repo()));
}

TEST_F(CliRoot, ARepositoryInsideAnotherIsItsOwn) {
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const fs::path inner = repo() / "vendor/inner";
    const GitRepository modules(repo() / ".git/modules/inner", std::string(40, 'b'));
    fs::create_directories(inner / "lib");
    spit(inner / ".git", "gitdir: ../../.git/modules/inner\n"); // a submodule's
    const auto r = run({"search", "parseConfig"}, {}, inner / "lib");
    EXPECT_EQ(r.exit, Exit::unusable);
    EXPECT_NE(r.err.find("no index for " + real(inner)), std::string::npos) << r.err;
}

TEST_F(CliRoot, OutsideARepositoryAnIndexAboveOrTheDirectoryItself) {
    fs::remove_all(repo() / ".git");
    const auto none = run({"search", "parseConfig"}, {}, sub());
    EXPECT_NE(none.err.find("no index for " + real(sub())), std::string::npos) << none.err;
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    EXPECT_EQ(root_asked_in(sub()), real(repo()));
}

// What lies in another user's directory is theirs to write: `/tmp/.ulsp` is no index of
// what stands in /tmp.
TEST_F(CliRoot, NothingIsTakenFromAnotherUsersDirectory) {
    using By = cache::WorkspaceRoot::By;
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const fs::path theirs = fs::canonical(repo());
    const auto not_theirs = [&](const fs::path& dir) { return dir != theirs; };
    const auto stopped = cache::workspace_root_of(sub(), not_theirs);
    EXPECT_EQ(stopped.root, fs::canonical(sub()));
    EXPECT_EQ(stopped.by, By::itself);
    EXPECT_EQ(stopped.note(), "");
    const auto mine = cache::workspace_root_of(sub());
    EXPECT_EQ(mine.root, theirs);
    EXPECT_EQ(mine.by, By::index);
    const auto gone = cache::workspace_root_of(repo() / "gone");
    EXPECT_EQ(gone.by, By::itself) << "a directory that was removed is not its parent";
    EXPECT_EQ(cache::workspace_root_of(repo(), not_theirs).root, theirs)
        << "the directory asked about is the caller's choice";
}

TEST_F(CliRoot, ANamedRootIsTakenAsItIs) {
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto r = run({"search", "parseConfig", "--root", "."}, {}, sub());
    EXPECT_EQ(r.exit, Exit::unusable);
    EXPECT_NE(r.err.find("no index for " + real(sub())), std::string::npos) << r.err;
}

// Claude Code opened in `~` starts ulsp there. Nobody means all of it as a project.
TEST_F(CliRoot, AHomeDirectoryIsIndexedOnlyWhenItSaysItIsAProject) {
    fs::create_directories(home() / "notes");
    spit(home() / "a.py", "def alpha():\n    pass\n");
    spit(home() / "notes/b.py", "def beta():\n    pass\n");
    for (const std::vector<std::string_view>& args :
         {std::vector<std::string_view>{"init"}, {"sync"}, {"search", "alpha"}, {"status"}}) {
        const auto refused = run(args, {}, home());
        EXPECT_EQ(refused.exit, Exit::usage) << args[0] << refused.out;
        EXPECT_NE(refused.err.find(real(home()) + " is your home directory, not a project"),
                  std::string::npos)
            << refused.err;
        EXPECT_NE(refused.err.find("put an ulsp.toml there"), std::string::npos) << refused.err;
    }
    EXPECT_FALSE(fs::exists(cache::cache_dir_for(home(), cache_env()) / cache::index_file));
    const auto named = run({"init", real(home())});
    EXPECT_EQ(named.exit, Exit::usage) << "also when it is asked for by name";
    const auto doctor = run({"doctor"}, {}, home());
    EXPECT_EQ(doctor.exit, Exit::ok) << doctor.out;
    EXPECT_NE(doctor.out.find("index: none: " + real(home()) + " is your home directory"),
              std::string::npos)
        << doctor.out;

    EXPECT_EQ(run({"init"}, {}, home() / "notes").exit, Exit::ok) << "what is in it is no home";
    spit(home() / "ulsp.toml", "");
    EXPECT_EQ(run({"init"}, {}, home()).exit, Exit::ok);
    EXPECT_NE(run({"search", "beta"}, {}, home()).out.find("notes/b.py"), std::string::npos);
}

TEST(CliRootPlaces, OnlyWhatHoldsAMachineOrAPersonIsNoProject) {
    const TempDir scratch;
    const fs::path home = fs::canonical(scratch.path());
    const cache::CacheEnv env{std::nullopt, home.string(), (home / "AppData/Local").string()};
    const auto refused = [&](const fs::path& dir) {
        return cache::no_project_in(dir, env).has_value();
    };
    EXPECT_TRUE(refused(home.root_path()));
    EXPECT_TRUE(refused(home));
    for (const char* below : {"work", ".config", "work/repo"}) {
        EXPECT_FALSE(refused(home / below)) << below;
    }
#if !defined(_WIN32)
    for (const char* system : {"/usr", "/etc", "/home", "/var", "/usr/lib", "/tmp", "/Users"}) {
        EXPECT_TRUE(refused(system)) << system;
    }
    // As a session that starts there names it: a link's target.
    for (const char* system : {"/bin", "/etc", "/home", "/lib", "/sbin", "/tmp", "/var"}) {
        std::error_code ec;
        if (const auto real = fs::canonical(system, ec); !ec) {
            EXPECT_TRUE(refused(real)) << system << " is " << real;
        }
    }
    // Where containers and servers keep the code.
    for (const char* code : {"/app", "/src", "/work", "/workspace", "/code", "/usr/src/app",
                             "/opt/app", "/srv", "/var/www/html", "/home/app/src", "/tmp/x"}) {
        EXPECT_FALSE(refused(code)) << code;
    }
#endif
    // Each of these says that it is one: dotfiles in git, a submodule's file, a configuration.
    for (const char* marker :
         {".git/HEAD", ".git", "ulsp.toml", ".ulsp/config.toml", ".ulsp/index.json"}) {
        spit(home / marker, "");
        EXPECT_FALSE(refused(home)) << marker;
        fs::remove_all(home / *fs::path(marker).begin());
        EXPECT_TRUE(refused(home)) << marker;
    }
}

} // namespace
} // namespace ulsp::test
