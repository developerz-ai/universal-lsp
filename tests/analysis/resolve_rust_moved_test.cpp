// Rust modules whose file a `#[path = ".."]` names: which file that is, whose module it
// is, and what lies beside it. Each layout here was built with rustc.
#include "project.hpp"
#include "rust_files.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

constexpr const char* kF = "pub fn f() {}\n";

std::string edges(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

void expect(const std::string& found, const std::string& line) {
    EXPECT_NE(found.find(line + "\n"), std::string::npos) << line << "\n in\n" << found;
}

void expect_no(const std::string& found, const std::string& part) {
    EXPECT_EQ(found.find(part), std::string::npos) << part << "\n in\n" << found;
}

TEST(RustMoved, ThePathIsTheFile) {
    const std::string use = "fn run() { crate::a::f(); }\n";

    struct Case {
        std::string path;
        std::string file;
    };

    for (const auto& c :
         {Case{"a.rs", "src/a.rs"}, Case{"./a.rs", "src/a.rs"}, Case{"real.rs", "src/real.rs"},
          Case{"a/mod.rs", "src/a/mod.rs"}, Case{"deep/in/x.rs", "src/deep/in/x.rs"},
          Case{"../out/x.rs", "out/x.rs"}}) {
        SCOPED_TRACE(c.path);
        const auto found = edges({{"src/lib.rs", "#[path = \"" + c.path + "\"]\nmod a;\n" + use},
                                  {"src/a.rs", "fn g() {}\n" + std::string(kF)},
                                  {c.file, kF}});
        expect(found, "src/lib.rs:run -calls[resolved]-> " + c.file + ":f");
    }
    const auto inner = edges({{"src/lib.rs", "mod outer { #[path = \"x.rs\"] pub mod a; }\n"
                                             "fn run() { outer::a::f(); }\n"},
                              {"src/outer/x.rs", kF},
                              {"src/x.rs", kF}});
    expect(inner, "src/lib.rs:run -calls[resolved]-> src/outer/x.rs:f");
    // At the top of a file that is no mod.rs too: its directory, not the module's.
    const auto other = edges({{"src/lib.rs", "mod foo;\n"},
                              {"src/foo.rs", "#[path = \"a.rs\"]\nmod a;\n"
                                             "fn run() { a::f(); }\n"},
                              {"src/foo/a.rs", kF},
                              {"src/a.rs", kF}});
    expect(other, "src/foo.rs:run -calls[resolved]-> src/a.rs:f");
    expect_no(other, "-> src/foo/a.rs");
}

// What the attribute does not say plainly is not guessed: the file of the module's name is
// no answer, and none is certain.
TEST(RustMoved, APathTheBuildDecidesIsNoFile) {
    const std::string use =
        "use crate::a::f;\nfn bare() { f(); }\nfn pathed() { crate::a::f(); }\n";
    for (const std::string attribute :
         {"#[cfg_attr(unix, path = \"real.rs\")]", "#[path = \"re\\x61l.rs\"]",
          "#[path = \"real.rs\"]\n#[path = \"other.rs\"]"}) {
        SCOPED_TRACE(attribute);
        const auto found = edges({{"src/lib.rs", attribute + "\nmod a;\n" + use},
                                  {"src/a.rs", kF},
                                  {"src/real.rs", kF}});
        expect_no(found, "calls[resolved]");
        expect_no(found, "-> src/a.rs"); // the import of the file too
    }
    // On an inline module, it moves the files of the modules in it.
    const auto inner = edges({{"src/lib.rs", "#[path = \"elsewhere\"]\nmod outer { pub mod a; }\n"
                                             "fn run() { outer::a::f(); }\n"},
                              {"src/outer/a.rs", kF},
                              {"src/elsewhere/a.rs", kF}});
    expect_no(inner, "calls[resolved]");
    expect_no(inner, "-> src/outer/a.rs:f");
    // The file of its name, and one below that, is no module of the crate: what they
    // call through `crate::` is not certain either.
    const auto stray = edges({{"src/lib.rs", "#[path = \"real.rs\"]\nmod a;\npub fn g() {}\n"},
                              {"src/a.rs", "pub mod b;\npub fn h() { crate::g(); }\n"},
                              {"src/a/b.rs", "pub fn i() { crate::g(); }\n"},
                              {"src/real.rs", kF}});
    expect_no(stray, "calls[resolved]");
    const auto kept =
        edges({{"src/lib.rs", "#[allow(dead_code)]\nmod a;\n" + use}, {"src/a.rs", kF}});
    for (const std::string from : {"bare", "pathed"}) {
        expect(kept, "src/lib.rs:" + from + " -calls[resolved]-> src/a.rs:f");
    }
}

// A file for each module, one in the other: the last of them is the crate's too.
TEST(RustMoved, AChainOfModulesBelowAMovedFileIsFollowedToItsEnd) {
    constexpr int depth = 100;
    Files files{{"src/lib.rs", "#[path = \"../deep/start.rs\"]\nmod start;\n"},
                {"deep/start.rs", "mod m;\n"}};
    std::string dir = "deep";
    for (int i = 1; i < depth; ++i) {
        files.emplace(dir + "/m.rs", "mod m;\nfn f() {}\n");
        dir += "/m";
    }
    files.emplace(dir + "/m.rs", "fn run() { super::f(); }\n");
    expect(edges(files), dir + "/m.rs:run -calls[resolved]-> " + dir + ".rs:f");
}

// The file is the module that names it: `super` and `crate` are read from there, however
// far it lies, and what `super` has private is in view.
TEST(RustMoved, TheFileIsTheModuleThatNamesIt) {
    const auto found =
        edges({{"src/lib.rs", "mod deep;\npub fn top() {}\n"},
               {"src/deep/mod.rs", "fn own() {}\nstruct S { n: u8 }\n"
                                   "#[cfg(test)]\n#[path = \"../deep_tests.rs\"]\nmod tests;\n"},
               {"src/deep_tests.rs", "use super::*;\nfn bare() { own(); crate::top(); }\n"
                                     "fn pathed() { super::own(); S { n: 1 }; }\n"
                                     "mod more { fn up() { super::super::own(); } }\n"}});
    const std::string from = "src/deep_tests.rs:";
    expect(found, from + "bare -calls[resolved]-> src/deep/mod.rs:own");
    expect(found, from + "bare -calls[resolved]-> src/lib.rs:top");
    expect(found, from + "pathed -calls[resolved]-> src/deep/mod.rs:own");
    expect(found, from + "pathed -writes[resolved]-> src/deep/mod.rs:S::n");
    expect(found, from + "more::up -calls[resolved]-> src/deep/mod.rs:own");
}

// `mod b;` of such a file lies beside it, as beside a mod.rs, and so on down.
TEST(RustMoved, ItsModulesLieBesideIt) {
    const auto found =
        edges({{"src/lib.rs", "#[path = \"other/real.rs\"]\npub mod a;\npub fn top() {}\n"
                              "fn run() { a::b::f(); a::b::c::f(); a::q::d::f(); }\n"},
               {"src/other/real.rs", "pub mod b;\npub mod q { pub mod d; }\nfn up() {}\n"},
               {"src/other/b.rs", "pub mod c;\npub fn f() { super::up(); }\n"},
               {"src/other/b/c.rs", "pub fn f() { super::super::up(); crate::top(); }\n"},
               {"src/other/q/d.rs", kF},
               {"src/other/real/b.rs", kF}});
    for (const std::string to : {"src/other/b.rs", "src/other/b/c.rs", "src/other/q/d.rs"}) {
        expect(found, "src/lib.rs:run -calls[resolved]-> " + to + ":f");
    }
    expect(found, "src/other/b.rs:f -calls[resolved]-> src/other/real.rs:up");
    expect(found, "src/other/b/c.rs:f -calls[resolved]-> src/other/real.rs:up");
    expect(found, "src/other/b/c.rs:f -calls[resolved]-> src/lib.rs:top");
    expect_no(found, "-> src/other/real/b.rs");
}

TEST(RustMoved, AChildOfAMovedModuleFindsItsParentAndCrate) {
    for (const std::string decoy : {"src/moved/parent/child.rs", "src/moved/parent/child/mod.rs"}) {
        SCOPED_TRACE(decoy);
        const auto found =
            edges({{"src/lib.rs", "#[path = \"moved/parent.rs\"]\nmod parent;\nfn root() {}\n"
                                  "fn run() { parent::child::f(); }\n"},
                   {"src/moved/parent.rs", "pub mod child;\nfn near() {}\n"},
                   {"src/moved/child.rs", "pub fn f() { super::near(); crate::root(); }\n"},
                   {decoy, kF}});
        expect(found, "src/lib.rs:run -calls[resolved]-> src/moved/child.rs:f");
        expect(found, "src/moved/child.rs:f -calls[resolved]-> src/moved/parent.rs:near");
        expect(found, "src/moved/child.rs:f -calls[resolved]-> src/lib.rs:root");
        expect_no(found, "-> " + decoy);
    }
}

TEST(RustMoved, TakenUsesOnlyTheLayoutsThatMountTheParent) {
    for (const std::string owner :
         {"", "mod moved;\n", "#[path = \"moved/container.rs\"] mod container;\n",
          "#[path = \"moved\"] mod container { pub mod parent; }\n"}) {
        SCOPED_TRACE(owner);
        test::Given given(
            {{"src/lib.rs",
              "#[path = \"moved/parent.rs\"]\nmod parent;\n" + owner + "use parent::child::f;\n"},
             {"src/moved/container.rs", "pub mod parent;\n"},
             {"src/moved.rs", "pub mod parent;\n"},
             {"src/moved/parent.rs", "pub mod child;\n"},
             {"src/moved/child.rs", kF},
             {"src/stray.rs", "#[path = \"moved\"] mod container { pub mod parent; }\n"},
             {"src/moved/parent/child.rs", kF}});
        const auto file = given.file("src/lib.rs");
        ASSERT_TRUE(file);
        const auto taken = resolve::RustLinks(given).taken(*file, 0, "f");
        EXPECT_EQ(given.said(taken), owner.empty()
                                         ? "src/moved/child.rs:f"
                                         : "src/moved/child.rs:f src/moved/parent/child.rs:f");
    }
}

TEST(RustMoved, TakenFindsAChildOfADeepPlainMount) {
    for (const int depth : {1, 66}) {
        SCOPED_TRACE(depth);
        Files files{{"Cargo.toml", test::kEdition2021}};
        std::string dir = "src";
        for (int i = 0; i < depth; ++i) {
            files[dir + (i == 0 ? "/lib.rs" : "/mod.rs")] = "mod m;\n";
            dir += "/m";
        }
        files["src/lib.rs"] += "#[path = \"" + dir.substr(4) + "/parent.rs\"] mod alias;\n";
        const auto owner = dir + "/mod.rs";
        files[owner] = "mod parent;\nuse self::parent::child::f;\n";
        files[dir + "/parent.rs"] = "pub mod child;\n";
        files[dir + "/child.rs"] = "pub fn other() {}\n";
        const auto child = dir + "/parent/child.rs";
        files[child] = kF;
        test::Given given(files);
        const auto file = given.file(owner);
        ASSERT_TRUE(file);
        EXPECT_EQ(given.said(resolve::RustLinks(given).taken(*file, 0, "f")), child + ":f");
    }
}

TEST(RustMoved, IncomingMountIndexWorkGrowsWithTheFiles) {
    class Counted final : public resolve::RustFiles {
    public:
        explicit Counted(const Files& sources) : given(sources) {}

        const extract::FileFacts* facts(resolve::FileId f) override { return given.facts(f); }

        std::string_view path(resolve::FileId f) override { return given.path(f); }

        std::optional<resolve::FileId> file(std::string_view p) override {
            ++lookups;
            return given.file(p);
        }

        const resolve::RustCrates& crates() override { return given.crates(); }

        std::vector<resolve::SymRef> macros(std::string_view n) override { return given.macros(n); }

        test::Given given;
        std::size_t lookups = 0;
    };

    const auto work = [](int depth) {
        Files files{{"Cargo.toml", test::kEdition2021}};
        std::vector<std::string> level{"src"};
        for (int d = 0; d < depth; ++d) {
            std::vector<std::string> next;
            for (const auto& dir : level) {
                files[dir + (d == 0 ? "/lib.rs" : "/mod.rs")] = "mod a; mod b;\n";
                next.push_back(dir + "/a");
                next.push_back(dir + "/b");
            }
            level = std::move(next);
        }
        for (const auto& dir : level) {
            files[dir + "/mod.rs"] = "mod parent; #[path = \"parent.rs\"] mod alias;\n"
                                     "use self::parent::child::f;\n";
            files[dir + "/parent.rs"] = "pub mod child;\n";
            files[dir + "/parent/child.rs"] = kF;
        }
        Counted counted(files);
        resolve::RustLinks links(counted);
        for (const auto& dir : level) {
            const auto file = counted.given.file(dir + "/mod.rs");
            EXPECT_EQ(counted.given.said(links.taken(*file, 0, "f")), dir + "/parent/child.rs:f");
        }
        return counted.lookups;
    };
    const auto few = work(3);
    const auto many = work(6);
    EXPECT_GT(few, 0U);
    EXPECT_LE(many, 12 * few);
}

TEST(RustMoved, TakenFindsAPlainMountThroughSiblingDirectories) {
    for (const std::string entry : {"src/other/entry.rs", "other/entry.rs", "tools/main.rs"}) {
        for (const bool mounted : {false, true}) {
            for (const bool warm : {false, true}) {
                SCOPED_TRACE(entry + std::to_string(mounted) + std::to_string(warm));
                const std::string target = "[[bin]]\nname = \"tool\"\npath = \"" + entry + "\"\n";
                test::Given given(
                    {{"Cargo.toml", test::kEdition2021 + (mounted ? target : "")},
                     {"src/lib.rs", "#[path = \"m/parent.rs\"] mod alias;\n"},
                     {entry, std::string("#[path = \"") +
                                 (entry.starts_with("src/") ? "../m" : "../src/m") +
                                 "/mod.rs\"] mod m; mod warm; #[path = \"warm.rs\"] mod alias; use "
                                 "warm::child::f;\n"},
                     {entry.substr(0, entry.rfind('/')) + "/warm.rs", "pub mod child;\n"},
                     {entry.substr(0, entry.rfind('/')) + "/warm/child.rs", kF},
                     {"src/m/mod.rs", "mod parent;\nuse self::parent::child::f;\n"},
                     {"src/m/parent.rs", "pub mod child;\n"},
                     {"src/m/parent/child.rs", kF},
                     {"src/m/child.rs", "pub fn other() {}\n"}});
                const auto file = given.file("src/m/mod.rs");
                ASSERT_TRUE(file);
                resolve::RustLinks links(given);
                if (warm) {
                    (void)links.taken(*given.file(entry), 0, "f");
                }
                EXPECT_EQ(given.said(links.taken(*file, 0, "f")),
                          mounted ? "src/m/parent/child.rs:f" : " untold");
            }
        }
    }
}

TEST(RustMoved, BesideOwnersDoNotMountChildrenUnderTheirFileStem) {
    for (const std::string owner :
         {"src/lib.rs", "src/main.rs", "src/outer/mod.rs", "src/entry.rs"}) {
        for (const std::string layout : {"child.rs", "child/mod.rs"}) {
            SCOPED_TRACE(owner + ":" + layout);
            const auto slash = owner.rfind('/');
            const auto dir = owner.substr(0, slash);
            const auto stem = owner.substr(slash + 1, owner.size() - slash - 4);
            test::Given given(
                {{"Cargo.toml",
                  test::kEdition2021 +
                      (owner == "src/entry.rs" ? "[lib]\npath = \"src/entry.rs\"\n" : "")},
                 {owner, "mod parent;\n#[path = \"" + stem +
                             "/parent.rs\"] mod moved;\n"
                             "use moved::child::f;\n"},
                 {dir + "/parent.rs", ""},
                 {dir + "/" + stem + "/parent.rs", "pub mod child;\n"},
                 {dir + "/" + stem + "/child.rs", kF},
                 {dir + "/" + stem + "/parent/" + layout, kF}});
            const auto file = given.file(owner);
            ASSERT_TRUE(file);
            EXPECT_EQ(given.said(resolve::RustLinks(given).taken(*file, 0, "f")),
                      dir + "/" + stem + "/child.rs:f");
        }
    }
}

TEST(RustMoved, APathOnlyOwnerDoesNotInventAPlainMount) {
    test::Given given({{"src/lib.rs", "#[path = \"moved/container.rs\"] mod container;\n"
                                      "#[path = \"moved/container/parent.rs\"] mod parent;\n"
                                      "use parent::child::f;\n"},
                       {"src/moved/container.rs", "pub mod parent;\n"},
                       {"src/moved/parent.rs", "pub fn unused() {}\n"},
                       {"src/moved/container/parent.rs", "pub mod child;\n"},
                       {"src/moved/container/child.rs", kF},
                       {"src/moved/container/parent/child.rs", kF}});
    const auto file = given.file("src/lib.rs");
    ASSERT_TRUE(file);
    EXPECT_EQ(given.said(resolve::RustLinks(given).taken(*file, 0, "f")),
              "src/moved/container/child.rs:f");
}

TEST(RustMoved, ADetachedCycleDoesNotProveAPlainMount) {
    test::Given given({{"Cargo.toml", test::kEdition2021},
                       {"src/lib.rs", "#[path = \"parent.rs\"] mod parent;\n"
                                      "use parent::child::f;\n"},
                       {"src/a.rs", "#[path = \"b.rs\"] mod b;\nmod parent;\n"},
                       {"src/b.rs", "#[path = \"a.rs\"] mod a;\n"},
                       {"src/parent.rs", "pub mod child;\n"},
                       {"src/child.rs", kF},
                       {"src/parent/child.rs", kF}});
    const auto file = given.file("src/lib.rs");
    ASSERT_TRUE(file);
    EXPECT_EQ(given.said(resolve::RustLinks(given).taken(*file, 0, "f")), "src/child.rs:f");
}

// `#[cfg(unix)] #[path = "unix.rs"] mod sys;` beside another for Windows: the build picks.
TEST(RustMoved, SeveralFilesOfOneModuleAreCandidates) {
    const std::string use = "fn run() { sys::f(); }\n";
    const std::string unix_one = "#[cfg(unix)]\n#[path = \"unix.rs\"]\nmod sys;\n";
    const auto two = edges({{"src/lib.rs", unix_one +
                                               "#[cfg(windows)]\n#[path = \"windows.rs\"]\n"
                                               "mod sys;\n" +
                                               use},
                            {"src/unix.rs", kF},
                            {"src/windows.rs", kF}});
    expect(two, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/unix.rs:f");
    expect(two, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/windows.rs:f");
    // One that names no file keeps the layout's.
    const auto own = edges({{"src/lib.rs", unix_one + "#[cfg(not(unix))]\nmod sys;\n" + use},
                            {"src/sys.rs", kF},
                            {"src/unix.rs", kF}});
    expect(own, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/unix.rs:f");
    expect(own, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/sys.rs:f");
}

// `#[path = "../common/mod.rs"] mod common;` in every test: one module in several crates.
// Named by two modules of one crate, whose it is decides what `super` means.
TEST(RustMoved, AFileOfSeveralModulesAnswersForWhatTheyShare) {
    const std::string test = "#[path = \"shared/util.rs\"]\nmod util;\nfn run() { util::f(); }\n";
    const auto shared =
        edges({{"Cargo.toml", "[package]\nname = \"app\"\nedition = \"2021\"\n"},
               {"src/lib.rs", "pub fn load() {}\n"},
               {"tests/a.rs", test},
               {"tests/b.rs", test},
               {"tests/shared/util.rs", "pub fn f() { app::load(); crate::run(); }\n"}});
    expect(shared, "tests/a.rs:run -calls[resolved]-> tests/shared/util.rs:f");
    expect(shared, "tests/shared/util.rs:f -calls[resolved]-> src/lib.rs:load");
    expect(shared, "tests/shared/util.rs:f -calls_candidate[heuristic of 2]-> tests/a.rs:run");
    const auto twice =
        edges({{"src/lib.rs", "mod a { #[path = \"../x.rs\"] mod x; fn g() {} }\n"
                              "mod b;\n"},
               {"src/b.rs", "#[path = \"x.rs\"]\nmod x;\nfn g() {}\n#[path = \"x.rs\"]\nmod y;\n"},
               {"src/x.rs", "fn run() { super::g(); }\n"}});
    expect_no(twice, "src/x.rs:run -calls[resolved]-> src/lib.rs");
}

// A test that reads a source file by `#[path]` makes it a module of the test as well. It
// stays the module of its crate, and what the crate may see of it stays certain.
TEST(RustMoved, AFileItsCrateDeclaresTooIsAModuleOfBoth) {
    struct Seen {
        std::string item;
        std::string use; // in src/web/user.rs
        std::string edge;
    };

    const std::vector<Seen> cases{
        {"pub(crate) fn f() {}", "crate::web::cat::f();", "calls[resolved]-> @:f"},
        {"pub(super) fn f() {}", "super::cat::f();", "calls[resolved]-> @:f"},
        {"pub(in crate::web) fn f() {}", "super::cat::f();", "calls[resolved]-> @:f"},
        {"pub fn f() {}", "super::cat::f();", "calls[resolved]-> @:f"},
        {"pub(crate) const MAX: u8 = 1;", "g(super::cat::MAX);", "reads[resolved]-> @:MAX"},
        {"pub(crate) enum K { One }", "g(super::cat::K::One);", "reads[resolved]-> @:K::One"},
        {"pub struct P;\nimpl P { pub(crate) fn new() {} }", "super::cat::P::new();",
         "calls[resolved]-> @:P::new"},
    };
    const Files crate{{"Cargo.toml", "[package]\nname = \"app\"\nedition = \"2021\"\n"},
                      {"src/lib.rs", "mod web;\n"},
                      {"src/web/mod.rs", "mod cat;\nmod user;\n"}};
    for (const auto& c : cases) {
        auto files = crate;
        files["src/web/cat.rs"] = c.item + "\nfn own() { deep(); }\nfn deep() {}\n";
        files["src/web/user.rs"] = "fn run() { " + c.use + " }\n";
        auto edge = "src/web/user.rs:run -" + c.edge;
        edge.replace(edge.find('@'), 1, "src/web/cat.rs");
        SCOPED_TRACE(c.item);
        expect(edges(files), edge);
        const std::string by = "#[path = \"../src/web/cat.rs\"]\nmod ";
        for (const Files& tests :
             {Files{{"tests/it.rs", by + "cat;\nfn t() { cat::own(); }\n"}},
              Files{{"tests/it.rs", by + "other;\n"}, {"tests/two.rs", by + "cat;\n"}},
              Files{{"src/lib.rs", "mod web;\n#[path = \"web/cat.rs\"]\nmod again;\n"}}}) {
            auto both = files;
            for (const auto& [path, text] : tests) {
                both[path] = text;
            }
            const auto found = edges(both);
            expect(found, edge);
            expect(found, "src/web/cat.rs:own -calls[resolved]-> src/web/cat.rs:deep");
        }
    }
    // What the file itself asks of the module above it is asked of both.
    auto files = crate;
    files["src/web/cat.rs"] = "fn run() { super::up(); crate::top(); }\n";
    files["src/web/mod.rs"] += "fn up() {}\n";
    files["src/lib.rs"] += "fn top() {}\n";
    expect(edges(files), "src/web/cat.rs:run -calls[resolved]-> src/web/mod.rs:up");
    expect(edges(files), "src/web/cat.rs:run -calls[resolved]-> src/lib.rs:top");
    files["tests/it.rs"] = "#[path = \"../src/web/cat.rs\"]\nmod cat;\nfn up() {}\nfn top() {}\n";
    const auto asked = edges(files);
    for (const std::string to :
         {"src/web/mod.rs:up", "tests/it.rs:up", "src/lib.rs:top", "tests/it.rs:top"}) {
        expect(asked, "src/web/cat.rs:run -calls_candidate[heuristic of 2]-> " + to);
    }
    // Its own modules lie below it in one and beside it in the other.
    files["src/web/cat.rs"] = "mod sub;\nfn run() { sub::f(); }\n";
    files["src/web/cat/sub.rs"] = "pub fn f() {}\n";
    expect(edges(files), "src/web/cat.rs:run -calls[resolved]-> src/web/cat/sub.rs:f");
    files["src/web/sub.rs"] = "pub fn f() {}\n";
    expect(edges(files), "src/web/cat.rs:run -calls_candidate[heuristic of 2]-> src/web/sub.rs:f");
}

TEST(RustMoved, ACycleEnds) {
    const auto found =
        edges({{"src/a.rs", "#[path = \"b.rs\"]\nmod b;\nfn run() { super::f(); crate::f(); }\n"},
               {"src/b.rs", "#[path = \"a.rs\"]\nmod a;\nfn run() { super::f(); crate::f(); }\n"},
               {"src/c.rs", "#[path = \"c.rs\"]\nmod c;\nfn run() { crate::f(); }\n"}});
    expect_no(found, "calls[resolved]");
}

// The attribute is in another file: a save of that one moves the answers.
TEST(RustMoved, ASaveOfTheAttributeMovesTheAnswers) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    const std::string rest = "mod tests;\nfn own() {}\npub fn run() { tests::f(); }\n";
    test::load(g, {{"src/lib.rs", rest},
                   {"src/x_tests.rs", "pub fn f() { super::own(); }\n"},
                   {"src/y_tests.rs", "pub fn f() { super::own(); }\n"}});
    expect_no(test::reference_edges(g), "calls[resolved]");
    for (const std::string file : {"x_tests.rs", "y_tests.rs"}) {
        SCOPED_TRACE(file);
        test::feed(g, "src/lib.rs", "#[path = \"" + file + "\"]\n" + rest);
        g.settle();
        const auto found = test::reference_edges(g);
        expect(found, "src/lib.rs:run -calls[resolved]-> src/" + file + ":f");
        expect(found, "src/" + file + ":f -calls[resolved]-> src/lib.rs:own");
        const std::string other = file == "x_tests.rs" ? "y_tests.rs" : "x_tests.rs";
        expect_no(found, "src/" + other + ":f -calls[resolved]");
    }
    // The file may come after the attribute that names it.
    test::feed(g, "src/lib.rs", "#[path = \"later.rs\"]\n" + rest);
    g.settle();
    expect_no(test::reference_edges(g), "calls[resolved]");
    test::feed(g, "src/later.rs", "pub fn f() { super::own(); }\n");
    g.settle();
    const auto found = test::reference_edges(g);
    expect(found, "src/lib.rs:run -calls[resolved]-> src/later.rs:f");
    expect(found, "src/later.rs:f -calls[resolved]-> src/lib.rs:own");
}

} // namespace
