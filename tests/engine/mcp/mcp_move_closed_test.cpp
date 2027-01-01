// Where `rename` of a path moves nothing from or to, whoever asks and whatever the files are, and
// what it takes for no path at all: a tool that may move code is not to install a hook, nor to put
// a file elsewhere than its answer says.
#include "moved_files.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ulsp::test::slurp;

constexpr auto kApply = R"(,"apply":true)";

class EngineMcpMoveClosed : public ulsp::test::FileMoves {
protected:
    void begin(std::map<std::string, std::string> files) {
        files_ = std::move(files);
        write_only(files_);
        start();
    }

    /// Asked to write or not, it answers `told`, and every file is where it was, and no other.
    void refuses(const std::string& from, const std::string& to, const std::string& told) {
        SCOPED_TRACE(from + " to " + to);
        for (const std::string more : {"", kApply}) {
            const auto before = entries();
            const auto r = move(from, to, more);
            EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
            EXPECT_NE(r.text.find(told), std::string::npos) << told << "\n" << r.text;
            EXPECT_NE(r.text.find("nothing was written"), std::string::npos) << r.text;
            expect_all(files_, r.text);
            EXPECT_EQ(entries(), before) << r.text;
        }
    }

    std::map<std::string, std::string> files_;

private:
    std::ptrdiff_t entries() const {
        return std::distance(fs::recursive_directory_iterator(repo()),
                             fs::recursive_directory_iterator());
    }
};

const std::map<std::string, std::string> kTools{
    {"tools/pre-commit", "#!/bin/sh\necho ran\n"},
    {"tools/x.ts", "export const K = 1\n"},
    {"src/till.ts", "export const till = 1\n"},
    {"src/main.ts", "import { K } from '../tools/x'\nimport { till } from './till'\n"},
    {".git/HEAD", "ref: refs/heads/main\n"},
    {".git/hooks/post-commit.ts", "export const mine = 1\n"},
    {"wt/.git", "gitdir: ../.git/worktrees/wt\n"},
    {"wt/a.ts", "export const a = 1\n"}};

// What is in `.git/hooks` is run by the next commit, and `.GIT` is that on many disks.
TEST_F(EngineMcpMoveClosed, WhatVersionControlKeeps) {
    begin(kTools);
    const std::string told = " is version control's own: what is put there may be run";
    const std::vector<std::pair<std::string, std::string>> cases{
        {"tools", ".git/hooks"},
        {"tools", "./.git/"},
        {"src/till.ts", ".git/hooks/till.ts"},
        {"src/till.ts", "sub/.GIT/hooks/till.ts"},
        {"tools", "sub/.Git"},
        {"src/till.ts", ".hg/till.ts"},
        {"tools", ".svn/hooks"},
        {"tools", "sub/.jj"},
        {".git/hooks", "src/hooks"},
        {".git/hooks/post-commit.ts", "src/post-commit.ts"},
        {".git", "./moved"},
        {"wt/.git", "./moved"}};
    for (const auto& [from, to] : cases) {
        refuses(from, to, told);
    }
    refuses("wt", "lib/wt", "wt/.git is version control's own, and is not moved");
}

// A repository has any name where nobody works in it, and Windows a short one for `.git`.
TEST_F(EngineMcpMoveClosed, ARepositoryByAnotherName) {
    begin({{"tools/x.ts", "export const K = 1\n"},
           {"store/shop/HEAD", "ref: refs/heads/main\n"},
           {"store/shop/objects/info/x", ""},
           {"store/shop/refs/heads/main", ""},
           {"store/at/HEAD", "0123456789abcdef0123456789abcdef01234567\n"}, // of no branch
           {"store/at/objects/info/x", ""},
           {"store/at/refs/heads/main", ""},
           {"docs/HEAD", "no repository\n"}});
    refuses("tools", "store/at/hooks", "store/at is version control's own");
    refuses("tools", "store/shop/hooks", "store/shop is version control's own");
    refuses("store/shop/refs", "./refs", "store/shop is version control's own");
    const auto r = move("tools", "docs/tools", kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
}

// git takes it for none either: `HEAD` has to say a branch or a commit.
TEST_F(EngineMcpMoveClosed, ADirectoryThatHasTheNamesOfARepositoryAlone) {
    begin({{"api/HEAD/x.ts", "export const x = 1\n"},
           {"api/objects/o.ts", "export const o = 1\n"},
           {"api/refs/r.ts", "export const r = 1\n"},
           {"notes/HEAD", "references: none\n"},
           {"notes/objects/o.ts", "export const o = 2\n"},
           {"notes/refs/r.ts", "export const r = 2\n"}});
    for (const std::string name : {"api", "notes"}) {
        const auto r = move(name, "lib/" + name, kApply);
        EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
        settle_disk();
    }
}

// The workspace itself is one, and `git worktree add` has put a checkout in it: that is anybody's.
TEST_F(EngineMcpMoveClosed, ARepositoryThatIsTheWorkspace) {
    begin({{"HEAD", "ref: refs/heads/main\n"},
           {"objects/info/x", ""},
           {"refs/heads/main", ""},
           {"tools/x.ts", "export const K = 1\n"},
           {"main/.git", "gitdir: ../worktrees/main\n"},
           {"main/a.ts", "export const a = 1\n"},
           {"main/b.ts", "import { a } from './a'\n"}});
    const std::string told = "the workspace is a bare repository, and ";
    refuses("tools", "./hooks", told + "tools is version control's own");
    refuses("refs/heads/main", "./tip", told + "refs/heads/main is version control's own");
    refuses("main/a.ts", "hooks/a.ts", told + "hooks/a.ts is version control's own");
    const auto r = move("main/a.ts", "main/lib/a.ts", kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(slurp(repo() / "main/b.ts"), "import { a } from './lib/a'\n");
}

// What goes there is out of every index, and its importers name what nobody finds.
TEST_F(EngineMcpMoveClosed, WhatNoIndexEverSees) {
    begin(kTools);
    const std::string told = " is some tool's own and never source, so no index sees what is in it";
    refuses("src/till.ts", ".ulsp-tmp-notes/till.ts", ".ulsp-tmp-notes" + told);
    refuses("src/till.ts", "src/.ULSP-tmp-1/till.ts", "src/.ULSP-tmp-1" + told);
    refuses("tools", ".ulsp/tools", ".ulsp" + told);
    refuses("src", "./src~", "src~" + told);
    const auto r = move("src/till.ts", ".github/till.ts", kApply);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
}

// A project can have `.git` indexed. No tool writes there for that.
TEST_F(EngineMcpMoveClosed, ASymbolOfAHook) {
    begin({{"ulsp.toml", "[index]\nexclude = [\"!.git/\", \"!.git\", \"!.git/**\"]\n"},
           {".git/HEAD", "ref: refs/heads/main\n"},
           {".git/hooks/p.js", "function foo() { return 1 }\n"},
           {"main.js", "console.log(1)\n"}});
    const auto r =
        call("rename", R"({"handle":".git/hooks/p.js:foo","new_name":"bar","apply":true})");
    EXPECT_NE(r.text.find(".git/hooks/p.js is version control's own, and is not written"),
              std::string::npos)
        << r.text;
    expect_all(files_, r.text);
}

// The disk reads a name to its zero byte: `src/evil.sh\0.ts` was put at `src/evil.sh`, and the
// answer said the other.
TEST_F(EngineMcpMoveClosed, APathWithAControlCharacterInIt) {
    begin(kTools);
    const std::string told = "has a control character in it";
    const std::string zero(1, '\0');
    for (const auto& to : {"src/evil.sh" + zero + ".ts", "src/a" + zero + "b.ts",
                           std::string("src/a\nb.ts"), std::string("src/\x1b[2Ja.ts"),
                           std::string("src/\x7f.ts"), std::string("src/\xc2\x9b.ts")}) {
        refuses("src/till.ts", to, told);
    }
    refuses("src", "lib" + zero + "x/", told);
    refuses("src/till.ts" + zero + "zz", "lib/till.ts", told);
}

#if defined(_WIN32)
// `a.ts:b.ts` is a stream of `a.ts` that no listing shows, and `a.ts.` is `a.ts`.
TEST_F(EngineMcpMoveClosed, ANameThatIsAnotherOne) {
    begin(kTools);
    for (const std::string to : {"src/a.sh:b.ts", "src/a.ts.", "lib./till.ts", "src/a?.ts"}) {
        refuses("src/till.ts", to, "has a sign or an end that Windows takes for another name");
    }
}
#endif

} // namespace
