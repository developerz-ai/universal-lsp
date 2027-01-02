// `rename` of a path after a call that was killed half way: it goes on from there, says "applied"
// only when all of it is done, and removes what the other had staged where a record says that
// nobody needs it. tests/engine/edit/killed_move_test.cpp has the kills themselves.
#include "../edit/stopped_calls.hpp"
#include "moved_files.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ulsp::test::aside_name;
using ulsp::test::new_name;
using ulsp::test::slurp;
using ulsp::test::staging_name;

constexpr auto kApply = R"(,"apply":true)";

class EngineMcpMoveStopped : public ulsp::test::FileMoves {
protected:
    bool there(const std::string& path) const {
        return fs::exists(fs::symlink_status(repo() / path));
    }

    /// Gives the file `old` the second name `now`.
    void link(const std::string& old, const std::string& now) const {
        fs::create_directories((repo() / now).parent_path());
        fs::create_hard_link(repo() / old, repo() / now);
    }

    /// Record a published copy and return the displaced source's path, keyed to that copy.
    std::string out_of_place(const std::string& before, const std::string& after,
                             const std::string& file, const std::string& now) const {
        const auto target = repo() / now;
        const auto source = repo() / "src" / file;
        const auto back = source.lexically_relative(target.parent_path()).generic_string();
        fs::create_directories(target.parent_path() /
                               new_name(before, after, target.filename().string(), back));
        return "src/" + aside_name(before, after, file, "../" + now, target) + "/" + file;
    }

    std::vector<std::string> names(const std::string& dir) const {
        std::vector<std::string> out;
        for (const auto& each : fs::directory_iterator(repo() / dir)) {
            out.push_back(each.path().filename().string());
        }
        std::ranges::sort(out);
        return out;
    }
};

// Killed after the first of the old files was gone: `a` is nowhere now, and `.a` is right. The new
// files are the old ones by a second name, or are there by a record.
TEST_F(EngineMcpMoveStopped, WhileTheOldFilesGo) {
    const std::string old_text = "import { y } from './y'\nimport { o } from '../o'\n";
    const std::string new_text = "import { y } from './y'\nimport { o } from '../../../src/o'\n";
    write_only({{"app/__init__.py", ""},
                {"app/core/__init__.py", ""},
                {"app/core/b.py", "from . import a\nfrom .a import V\n"},
                {"new/__init__.py", ""},
                {"new/core/a.py", "V = 1\n"},
                {"src/a/x.ts", old_text},
                {"src/o.ts", "export const o = 1\n"},
                {"lib/b/a/x.ts", new_text},
                {"lib/b/a/y.ts", "export const y = 1\n"}});
    link("app/core/__init__.py", "new/core/__init__.py");
    link("app/core/b.py", "new/core/b.py");
    fs::create_directories(repo() / "lib/b/a" /
                           new_name(old_text, new_text, "x.ts", "../../../src/a/x.ts"));
    start();
    const auto r = move("app/core", "new/core", kApply, 2);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_FALSE(there("app/core")) << r.text;
    settle_disk();
    const auto scripts = move("src/a", "lib/b/a", kApply, 1);
    EXPECT_TRUE(scripts.text.starts_with("status: applied\n")) << scripts.text;
    EXPECT_NE(scripts.text.find("the old one is gone (1):\n- lib/b/a/x.ts\n"), std::string::npos)
        << scripts.text;
    EXPECT_FALSE(there("src/a")) << scripts.text;
    EXPECT_EQ(names("lib/b/a"), (std::vector<std::string>{"x.ts", "y.ts"})) << scripts.text;
}

TEST_F(EngineMcpMoveStopped, WithAnOldFileOutOfItsPlace) {
    const std::string text = "export const a = 1\n";
    write_only({{"src/b.ts", "export const b = 1\n"}, {"lib/a.ts", text}});
    const auto aside = out_of_place(text, text, "a.ts", "lib/a.ts");
    write_all({{aside, text}});
    start();
    const auto r = move("src/a.ts", "lib/a.ts", kApply, 1);
    EXPECT_TRUE(r.text.starts_with("status: applied\nsummary: src/a.ts → lib/a.ts: a call that was "
                                   "stopped had moved it"))
        << r.text;
    EXPECT_EQ(names("src"), (std::vector<std::string>{"b.ts"})) << r.text;

    // The new file is another one by now: the old one comes back, and nothing else is done.
    write_all({{"lib/a.ts", "export const a = 2\n"}, {aside, text}});
    settle_disk();
    const auto back = move("src/a.ts", "lib/a.ts", kApply);
    EXPECT_TRUE(back.text.starts_with("status: refused\n")) << back.text;
    EXPECT_NE(back.text.find("- src/a.ts\n"), std::string::npos) << back.text;
    EXPECT_EQ(slurp(repo() / "src/a.ts"), text);
}

// The same call may say the directory alone, and the workspace itself is one.
TEST_F(EngineMcpMoveStopped, WithAnOldFileOutOfItsPlaceOnTheWayIntoADirectory) {
    const std::string text = "export const a = 1\n";
    write_only({{"src/b.ts", "export const b = 1\n"}});
    start();
    for (const auto& [into, now] :
         {std::pair<std::string, std::string>{".", "a.ts"}, {"./", "a.ts"}, {"lib/", "lib/a.ts"}}) {
        SCOPED_TRACE(into);
        write_all({{now, text}});
        write_all({{out_of_place(text, text, "a.ts", now), text}});
        settle_disk();
        const auto r = move("src/a.ts", into, kApply, 1);
        EXPECT_TRUE(r.text.starts_with("status: applied\nsummary: src/a.ts → " + now +
                                       ": a call that was stopped had moved it"))
            << r.text;
        EXPECT_EQ(names("src"), (std::vector<std::string>{"b.ts"})) << r.text;
    }
}

// The script is where it was to go, and its declarations still have their old name: that is half
// of the move, and so it is ended, or said.
TEST_F(EngineMcpMoveStopped, WithTheDeclarationsAtTheirOldPlace) {
    const std::string script = "export const till = 1;\n";
    const std::string types = "export const till: number;\n";
    write_only({{"src/till.d.ts", types}, {"lib/till.js", script}});
    const auto aside = out_of_place(script, script, "till.js", "lib/till.js");
    write_all({{aside, script}});
    link("src/till.d.ts", "lib/till.d.ts");
    start();
    const auto r = move("src/till.js", "lib/till.js", kApply, 2);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_FALSE(there("src/till.d.ts")) << r.text;
    EXPECT_EQ(names("lib"), (std::vector<std::string>{"till.d.ts", "till.js"})) << r.text;

    // Not where the new declarations are somebody else's.
    write_all({{out_of_place(script, script, "till.js", "lib/till.js"), script},
               {"src/till.d.ts", types},
               {"lib/till.d.ts", "export const till: string;\n"}});
    settle_disk();
    const auto half = move("src/till.js", "lib/till.js", kApply);
    EXPECT_TRUE(half.text.starts_with("status: error\n")) << half.text;
    EXPECT_NE(half.text.find("src/till.d.ts, its declarations, is still there: lib/till.d.ts is "
                             "there already"),
              std::string::npos)
        << half.text;
    EXPECT_EQ(slurp(repo() / "src/till.d.ts"), types);
    EXPECT_EQ(slurp(repo() / "lib/till.d.ts"), "export const till: string;\n");
    // Whose they are, somebody has said by then. The script is there, so they go alone.
    const std::string alone = "settle, then move src/till.d.ts to lib/till.d.ts by itself: ";
    EXPECT_NE(half.text.find(alone), std::string::npos) << half.text;
    fs::remove(repo() / "lib/till.d.ts");
    settle_disk();
    const auto rest = move("src/till.d.ts", "lib/till.d.ts", kApply);
    EXPECT_TRUE(rest.text.starts_with("status: applied\n")) << rest.text;
    EXPECT_EQ(slurp(repo() / "lib/till.d.ts"), types);
    EXPECT_EQ(names("lib"), (std::vector<std::string>{"till.d.ts", "till.js"})) << rest.text;
}

// Only the declarations were still on their way, which go before the script, and somebody has
// removed that since: it is at neither place, and nothing says that it was moved. Nor does a file
// of somebody's own that is called so at the new one.
TEST_F(EngineMcpMoveStopped, WithTheDeclarationsOnTheirWayAndNoScript) {
    const std::string types = "export const till: number;\n";
    write_only({{"src/b.ts", "export const b = 1\n"}, {"lib/till.d.ts", types}});
    start();
    for (const bool other : {false, true}) {
        write_all({{out_of_place(types, types, "till.d.ts", "lib/till.d.ts"), types}});
        if (other) {
            write_all({{"lib/till.js", "export const mine = 1;\n"}});
        }
        settle_disk();
        const auto r = call("rename", to_move("src/till.js", "lib/till.js", kApply));
        EXPECT_TRUE(r.text.starts_with("status: not_found\n")) << r.text;
        EXPECT_EQ(slurp(repo() / "lib/till.d.ts"), types);
        EXPECT_EQ(names("src"), (std::vector<std::string>{"b.ts"})) << r.text;
    }
}

// Whether a call in another container is at work, nobody sees from here: what it has out of its
// place is told, and it is for whoever knows to put it back.
TEST_F(EngineMcpMoveStopped, WithAnOldFileThatACallInAnotherContainerHas) {
    const std::string text = "export const a = 1\n";
    write_only({{"src/b.ts", "export const b = 1\n"}, {"lib/a.ts", text}});
    const auto dir =
        "src/" + aside_name(text, text, "a.ts", "../lib/a.ts", repo() / "lib/a.ts", "0badcafe-");
    write_all({{dir + "/a.ts", text}});
    start();
    for (const std::string more : {"", kApply}) {
        const auto r = move("src/a.ts", "lib/a.ts", more);
        EXPECT_TRUE(r.text.starts_with("status: refused\nsummary: src/a.ts is out of its place: a "
                                       "call in another container has it in " +
                                       dir + "/"))
            << r.text;
        EXPECT_NE(r.text.find("move it back by hand"), std::string::npos) << r.text;
        EXPECT_NE(r.text.find("\n- " + dir +
                              "/  the file of it belongs to src/a.ts  made in "
                              "another container"),
                  std::string::npos)
            << r.text;
        EXPECT_EQ(slurp(repo() / dir / "a.ts"), text);
    }
}

// What it had staged is no part of the directory. By its record it goes; without one it stays,
// whatever it says, and is told.
TEST_F(EngineMcpMoveStopped, WhatItHadStaged) {
    const std::map<std::string, std::string> files{{"src/a/x.ts", "import { o } from '../o'\n"},
                                                   {"src/o.ts", "export const o = 1\n"},
                                                   {"src/m.ts", "import './a/x'\n"}};
    const std::string new_x = "import { o } from '../../src/o'\n";
    const auto whole = new_name(files.at("src/a/x.ts"), new_x, "x.ts", "../../src/a/x.ts");
    const auto part = staging_name('w', files.at("src/m.ts"), "import '../lib/a/x'\n", "m.ts");
    write_only(files);
    write_all({{"lib/a/" + whole + "/x.ts", new_x},
               {"src/" + part + "/" + ulsp::test::unfinished_name, "import '../lib/"}, // no space
               {"src/.ulsp-tmp-4/n.ts", "somebody's\n"},          // of another edit: not known here
               {"src/.ulsp-tmp-5/m.ts", files.at("src/m.ts")},    // perhaps the one copy of a save
               {"src/.ulsp-tmp-notes/draft", "import '../lib"}}); // no directory of ours
    fs::create_directories(repo() / "src/a" / staging_name('w', "a", "b", "z.ts"));
    start();
    const auto r = call("rename", to_move("src/a", "lib/a", kApply));
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(names("lib/a"), (std::vector<std::string>{"x.ts"})) << r.text;
    EXPECT_FALSE(there("src/a")) << r.text;
    EXPECT_FALSE(there("src/" + part)) << r.text;
    EXPECT_EQ(slurp(repo() / "src/.ulsp-tmp-4/n.ts"), "somebody's\n");
    EXPECT_EQ(slurp(repo() / "src/.ulsp-tmp-5/m.ts"), files.at("src/m.ts"));
    EXPECT_EQ(slurp(repo() / "src/.ulsp-tmp-notes/draft"), "import '../lib");
    EXPECT_EQ(slurp(repo() / "src/m.ts"), "import '../lib/a/x'\n");
    for (const std::string left : {"src/.ulsp-tmp-4", "src/.ulsp-tmp-5", "src/.ulsp-tmp-notes"}) {
        EXPECT_NE(r.text.find("\n- " + left + "/\n"), std::string::npos) << left << r.text;
    }
}

// The old texts of the files that it had written are beside them, in directories that say so.
// Another process may be at work in the third one.
TEST_F(EngineMcpMoveStopped, WhatItHadReplaced) {
    const std::string now = "import '../lib/b'\n";
    write_only({{"src/a.ts", "export const a = 1\n"}, {"src/use.ts", now}});
    const auto name = [&](const std::string& before, long process = ulsp::test::nobody) {
        return "src/" + staging_name('w', before, now, "use.ts", process) + "/use.ts";
    };
    const auto replaced = name("import './b'\n");
    const auto saved = name("import './c'\n");
    const auto at_work = name("import './d'\n", 1);
    write_all({{replaced, "import './b'\n"}, {saved, "a save\n"}, {at_work, "import './d'\n"}});
    start();
    const auto r = call("rename", to_move("src/a.ts", "lib/a.ts", kApply));
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_FALSE(there(replaced)) << r.text;
    EXPECT_EQ(slurp(repo() / saved), "a save\n");
    EXPECT_NE(r.text.find("left by a call that was stopped: look what is in it, then remove it "
                          "(1):\n- " +
                          saved.substr(0, saved.rfind('/') + 1) + "\n"),
              std::string::npos)
        << r.text;
#if !defined(_WIN32) // there no process has the number 1
    EXPECT_TRUE(there(at_work)) << r.text;
#endif
}

// Killed right behind the swap that took a save out of its place, and then the old file was edited:
// the new file is in the way of the same call. It is ours, and the save is in a directory that
// nobody looks into, so both are said, whether the call is to write or not.
TEST_F(EngineMcpMoveStopped, WhatItHasPutThereIsInTheWay) {
    const std::string old_text = "import './o'\nexport const till = 1\n";
    const std::string new_text = "import '../src/o'\nexport const till = 1\n";
    const std::string was = "import './src/till'\n";
    const std::string now = "import './lib/till'\n";
    const auto save = staging_name('w', was, now, "main.ts");
    const auto part = staging_name('w', was, now, "other.ts");
    write_only({{"src/till.ts", old_text + "// more\n"},
                {"src/o.ts", "export const o = 1\n"},
                {"lib/till.ts", new_text},
                {"main.ts", now},
                {"other.ts", was},
                {save + "/main.ts", was + "// a save\n"},
                {part + "/other.ts", now}});
    fs::create_directories(repo() / "lib" /
                           new_name(old_text, new_text, "till.ts", "../src/till.ts"));
    start();
    const std::string told = "look what is in it, then remove it (1):\n- " + save + "/\n";
    const std::string ours =
        "lib/till.ts is there already: a call that was stopped has put it there";
    for (const std::string more : {"", kApply}) {
        const auto r = move("src/till.ts", "lib/till.ts", more);
        EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
        EXPECT_NE(r.text.find(ours + ", and nobody has written to it since"), std::string::npos)
            << r.text;
        EXPECT_NE(r.text.find(told), std::string::npos) << r.text;
        const auto other = move("src/o.ts", "lib/o.ts", "");
        EXPECT_TRUE(other.text.starts_with("status: preview\n")) << other.text;
        EXPECT_NE(other.text.find(told), std::string::npos) << other.text;
    }
    write_all({{"lib/till.ts", "mine\n"}});
    settle_disk();
    const auto r = move("src/till.ts", "lib/till.ts", kApply);
    EXPECT_NE(r.text.find(ours + ", and it was saved since"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find(told), std::string::npos) << r.text;
    EXPECT_EQ(slurp(repo() / save / "main.ts"), was + "// a save\n");
}

// On a disk that cannot swap two files nothing has the name of one for a moment, and a call was
// killed then. A plan that is made now lacks what is in it, so each write that counts uses gives it
// back first, and says to call again. So does an edit of what is in that file.
TEST_F(EngineMcpMoveStopped, AWriteGivesAFileBackThatHasNoNameFirst) {
    const std::string tax = "export function tax() {\n  return 1\n}\n";
    const std::string user = "import { tax } from './rates'\nexport const due = tax()\n";
    const auto dir = "src/" + staging_name('w', user, "// new\n" + user, "user.ts");
    write_only({{"src/rates.ts", tax}});
    start();
    const std::vector<std::pair<std::string, std::string>> writes{
        {"edit_symbol", R"("handle":"due","op":"replace_body","text":"export const due = 2")"},
        {"edit_symbol", R"("handle":"tax","op":"delete")"},
        {"rename", R"("handle":"tax","new_name":"duty")"},
        {"rename", R"("handle":"src/rates.ts","new_name":"src/duty.ts")"}};
    for (const auto& [tool, asked] : writes) {
        SCOPED_TRACE(tool + " " + asked);
        fs::remove(repo() / "src/user.ts");
        write_all({{dir + "/user.ts", user},
                   {dir + "/" + ulsp::edit::detail::staged_name, "// new\n" + user}});
        settle_disk();
        static_cast<void>(call(tool, "{" + asked + "}"));
        EXPECT_FALSE(there("src/user.ts")) << "a preview writes nothing";
        const auto r = call(tool, "{" + asked + R"(,"apply":true})");
        EXPECT_TRUE(r.text.starts_with("status: refused\nsummary: a call that was stopped had 1 "
                                       "file out of place, now put back"))
            << r.text;
        EXPECT_NE(r.text.find("- src/user.ts\n"), std::string::npos) << r.text;
        EXPECT_EQ(slurp(repo() / "src/user.ts"), user);
        EXPECT_EQ(slurp(repo() / "src/rates.ts"), tax);
        EXPECT_EQ(names("src"), (std::vector<std::string>{"rates.ts", "user.ts"}));
    }
    settle_disk();
    static_cast<void>(call("rename", "{" + writes[2].second + "}")); // the last one lacked user.ts
    const auto r = call("rename", "{" + writes[2].second + R"(,"apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(slurp(repo() / "src/user.ts"),
              "import { duty } from './rates'\nexport const due = duty()\n");
}

// It writes one file and counts no use: it does not go through the workspace for that.
TEST_F(EngineMcpMoveStopped, AnEditThatKeepsTheNameLooksForNoOtherFile) {
    const std::string user = "import { tax } from './rates'\n";
    const auto dir = "src/" + staging_name('w', user, "2\n", "user.ts");
    write_only({{"src/rates.ts", "export function tax() {\n  return 1\n}\n"},
                {dir + "/user.ts", user},
                {dir + "/" + ulsp::edit::detail::staged_name, "2\n"}});
    start();
    const auto r = call("edit_symbol", R"({"handle":"tax","op":"replace_body","apply":true,)"
                                       R"("text":"export function tax() {\n  return 2\n}"})");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(slurp(repo() / "src/rates.ts"), "export function tax() {\n  return 2\n}\n");
    EXPECT_FALSE(there("src/user.ts")) << "nobody has looked";
    EXPECT_EQ(slurp(repo() / dir / "user.ts"), user);
}

// Whether the call in another container is at work is not seen: nothing is written without the
// file.
TEST_F(EngineMcpMoveStopped, NothingIsWrittenWhileAnotherContainerHasAFile) {
    const std::string tax = "export function tax() {\n  return 1\n}\n";
    const auto dir =
        "src/" + staging_name('w', "1\n", "2\n", "user.ts", ulsp::test::nobody, "0badcafe-");
    write_only({{"src/rates.ts", tax},
                {dir + "/user.ts", "1\n"},
                {dir + "/" + ulsp::edit::detail::staged_name, "2\n"}});
    start();
    const auto r = call("rename", R"({"handle":"tax","new_name":"duty","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: refused\nsummary: src/user.ts is out of its place: a "
                                   "call in another container has it in " +
                                   dir + "/"))
        << r.text;
    EXPECT_EQ(slurp(repo() / "src/rates.ts"), tax);
    EXPECT_FALSE(there("src/user.ts"));
}

// Nor is a file gone that such a call has out of its place.
TEST_F(EngineMcpMoveStopped, APreviewSaysWhereAnOldFileIs) {
    const std::string text = "export const a = 1\n";
    const auto aside = "src/" + aside_name(text, text, "a.ts", "../lib/a.ts", repo() / "lib/a.ts");
    write_only({{"src/b.ts", "export const b = 1\n"}, {aside + "/a.ts", text}});
    start();
    const auto told = "\n- " + aside + "/  the file of it belongs to src/a.ts\n";
    const auto file = move("src/a.ts", "lib/a.ts");
    EXPECT_TRUE(file.text.starts_with("status: refused\nsummary: src/a.ts is out of its place: a "
                                      "call that was stopped has it in " +
                                      aside + "/"))
        << file.text;
    EXPECT_NE(file.text.find(told), std::string::npos) << file.text;
    const auto directory = move("src", "./lib");
    EXPECT_TRUE(directory.text.starts_with("status: preview\n")) << directory.text;
    EXPECT_NE(directory.text.find(told), std::string::npos) << directory.text;
    const auto back = move("src/a.ts", "lib/a.ts", kApply);
    EXPECT_NE(back.text.find("now put back"), std::string::npos) << back.text;
    EXPECT_EQ(slurp(repo() / "src/a.ts"), text);
}

} // namespace
