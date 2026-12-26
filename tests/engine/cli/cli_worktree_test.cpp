// A checkout without an index of its own starts from another checkout's of the same
// repository, whether or not that repository has a main work tree — and what it answers
// is about its own files, as an index built from nothing would say it.
#include "../workspace/git_repository.hpp"
#include "cli_fixture.hpp"
#include "engine/cache/checkpoint.hpp"
#include "engine/cache/overlay.hpp"
#include "engine/cache/usage.hpp"

#include <chrono>

namespace ulsp::test {
namespace {

using cli::Exit;

const std::string first(40, 'a');
const std::string second(40, 'b');

class CliWorktree : public CliFixture {
protected:
    fs::path at(const std::string& name) const { return scratch_.path() / name; }

    fs::path cache_of(const std::string& name) const {
        return cache::cache_dir_for(at(name), cache_env());
    }

    /// A worktree of the bare repository with the fixture's files.
    void worktree(const std::string& name, const std::string& commit) {
        copy_tree(ULSP_POLYGLOT_FIXTURE, at(name));
        bare_.worktree(at(name), commit);
    }

    /// `init`, and "<loaded_from> <files parsed>".
    std::string init(const std::string& name) {
        const std::string root = at(name).string();
        const auto r = run({"init", root, "--json", "--no-marker"});
        EXPECT_EQ(r.exit, Exit::ok) << r.out << r.err;
        const auto doc = r.json();
        const auto data = doc.root().require("data");
        return std::string(data.require("loaded_from").as_string()) + " " +
               std::to_string(data.require("parsed").as_int());
    }

    std::string base_of(const std::string& name) const {
        return cache::read_meta(cache_of(name)).base_dir;
    }

    void written(const std::string& name, int seconds_ago) const {
        fs::last_write_time(cache_of(name) / cache::index_file,
                            now_ - std::chrono::seconds(seconds_ago));
    }

    /// What `ulsp map` says of the code: the answer without its epoch.
    /// But for the lines that name the root or count its versions.
    std::string map_of(const fs::path& root) {
        const std::string dir = root.string();
        std::string out = run({"map", "--root", dir}).out;
        for (const auto* start : {"index: ", "next: "}) {
            if (const auto line = out.find(start); line != std::string::npos) {
                out.erase(line, out.find('\n', line) - line);
            }
        }
        return out;
    }

    const fs::file_time_type now_ = fs::file_time_type::clock::now();
    GitRepository bare_{scratch_.path() / "project.git"};
};

TEST_F(CliWorktree, TheSecondWorktreeOfABareRepositoryStartsFromTheFirst) {
    worktree("one", first);
    worktree("two", first);
    EXPECT_TRUE(init("one").starts_with("none "));
    EXPECT_EQ(init("two"), "base 0") << "the same commit: nothing left to parse";
    EXPECT_EQ(base_of("two"), cache_of("one").string());
    EXPECT_EQ(init("two"), "own 0");
    EXPECT_EQ(init("one"), "own 0");
    EXPECT_EQ(base_of("one"), "") << "the first stands on its own";
}

TEST_F(CliWorktree, WhatAnswersIsThisWorktreeAndNotTheOneItStartedFrom) {
    worktree("one", first);
    worktree("two", second);
    spit(at("one") / "src/only_one.ts", "export function onlyInOne() {}\n");
    spit(at("two") / "src/config.ts", "export function parseConfig() {}\n");
    init("one");
    EXPECT_EQ(init("two"), "base 1");
    const std::string two = at("two").string();
    EXPECT_EQ(run({"symbol", "onlyInOne", "--root", two}).exit, Exit::verdict_false);

    const fs::path fresh = at("fresh");
    copy_tree(two, fresh);
    fs::remove(fresh / ".git");
    ASSERT_EQ(run({"init", fresh.string()}).exit, Exit::ok);
    EXPECT_EQ(map_of(two), map_of(fresh));
}

// A question before any `init` answers from the other checkout's index: about the files
// that are here, never naming one that is not.
TEST_F(CliWorktree, AQuestionBeforeInitNamesNoFileThatIsNotHere) {
    worktree("one", first);
    worktree("two", second);
    spit(at("one") / "src/only_one.ts", "export function onlyInOne() {}\n");
    init("one");
    const std::string two = at("two").string();
    EXPECT_EQ(run({"symbol", "parseConfig", "--root", two}).exit, Exit::ok);
    const auto gone = run({"symbol", "onlyInOne", "--root", two});
    EXPECT_EQ(gone.exit, Exit::verdict_false) << gone.out;
}

TEST_F(CliWorktree, TheHookNamesNoFileThatIsNotHere) {
    worktree("one", first);
    worktree("two", second);
    spit(at("one") / "src/only_one.ts", "export function onlyInOne() {}\n");
    init("one");
    const auto hint = [&](const std::string& pattern) {
        const std::string event = R"({"tool_name":"Grep","cwd":")" + at("two").generic_string() +
                                  R"(","tool_input":{"pattern":")" + pattern + "\"}}";
        return run({"hook", "pre-tool-use"}, event).out;
    };
    EXPECT_NE(hint("parseConfig").find("src/config.ts"), std::string::npos);
    EXPECT_EQ(hint("onlyInOne"), "");
}

TEST_F(CliWorktree, TheNearestIndexIsTheOneAtTheSameCommitThenTheOneWrittenLast) {
    for (const auto& [name, commit] :
         {std::pair{"a", first}, std::pair{"b", second}, std::pair{"c", second}}) {
        worktree(name, commit);
    }
    // Each on its own, as three first starts at once would leave them.
    for (const char* name : {"a", "b", "c"}) {
        const std::string root = at(name).string();
        ASSERT_EQ(run({"index", "--rebuild", root, "--no-marker"}).exit, Exit::ok);
        EXPECT_EQ(base_of(name), "") << "a rebuild takes nothing from another index";
    }
    written("a", 30);
    written("b", 20);
    written("c", 10);
    worktree("at-first", first);
    worktree("at-second", second);
    worktree("elsewhere", std::string(40, 'c'));
    const auto base = [&](const char* name) {
        return cache::default_base_dir(at(name), cache_env()).value_or("");
    };
    EXPECT_EQ(base("at-first"), cache_of("a"));
    EXPECT_EQ(base("at-second"), cache_of("c"));
    EXPECT_EQ(base("elsewhere"), cache_of("c"));
    written("c", 20);
    written("b", 20);
    EXPECT_EQ(base("elsewhere"), cache_of("b")) << "written at once: by path";
}

// Every worktree stands on one index, never on each other: no chain grows with each new
// one, and no two can stand on one another.
TEST_F(CliWorktree, AWorktreeThatStandsOnAnotherIsNobodysBase) {
    worktree("one", first);
    worktree("two", second);
    worktree("three", second);
    init("one");
    init("two");
    EXPECT_TRUE(init("three").starts_with("base "));
    EXPECT_EQ(base_of("three"), cache_of("one").string());
}

TEST_F(CliWorktree, WithoutAUsableIndexItIsBuiltFromSource) {
    worktree("one", first);
    worktree("two", first);
    init("one");
    spit(cache_of("one") / cache::index_file, "not an index");
    EXPECT_TRUE(init("two").starts_with("none ")) << "a damaged one";
    EXPECT_EQ(base_of("two"), "");
}

TEST_F(CliWorktree, ABaseThatWentAwayCostsAParseAndNoAnswer) {
    worktree("one", first);
    worktree("two", first);
    init("one");
    ASSERT_EQ(init("two"), "base 0");
    const auto before = map_of(at("two"));
    fs::remove_all(cache_of("one")); // `git worktree remove`, and the sweep after it
    fs::remove_all(at("one"));
    fs::remove_all(bare_.git_dir() / "worktrees/one");
    const auto again = init("two");
    EXPECT_NE(again, "own 0") << "its own index held only what differed";
    EXPECT_EQ(map_of(at("two")), before);
    EXPECT_EQ(init("two"), "own 0") << "and now it stands on its own";
}

TEST_F(CliWorktree, ADirectoryOfAWorktreeStartsFromTheSameDirectoryOfAnother) {
    worktree("one", first);
    worktree("two", first);
    init("one/src");
    EXPECT_EQ(init("two/src"), "base 0");
    EXPECT_EQ(base_of("two/src"), cache_of("one/src").string());
    EXPECT_TRUE(init("two").starts_with("none ")) << "an index of `src/` is not one of the whole";
}

} // namespace
} // namespace ulsp::test
