// Multi-root from day one (spec §11): every `workspaceFolders` entry gets its
// own index; a document resolves in the folder that contains it; workspace
// symbols search them all; folders come and go with didChangeWorkspaceFolders.
#include "../daemon/repo_fixture.hpp"
#include "lsp_fixture.hpp"

#include <atomic>
#include <memory>
#include <set>
#include <string>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace ulsp::test {
namespace {

class LspMultiRoot : public LspFixture {
protected:
    void SetUp() override {
        fs::create_directories(other() / "lib");
        spit(other() / "lib/greeting.py", "def greet(name):\n    return name\n");
        spit(other() / "lib/app.py", "from lib.greeting import greet\n\n"
                                     "def run():\n    return greet(\"x\")\n");
        start(R"(["utf-16"])",
              {lsp::path_to_uri(fs::canonical(repo())), lsp::path_to_uri(fs::canonical(other()))});
        settle_index();
    }

    fs::path other() const { return scratch_.path() / "other"; }

    std::set<std::string> symbol_files(const std::string& query) {
        std::set<std::string> files;
        for (const auto& hit :
             request("workspace/symbol", R"({"query":")" + query + R"("})").result().elements()) {
            files.emplace(hit.require("location").require("uri").as_string());
        }
        return files;
    }

    std::size_t folder_count() {
        return request("ulsp/status", "{}").result().require("folders").elements().size();
    }
};

TEST_F(LspMultiRoot, EachDocumentResolvesInItsOwnFolder) {
    const auto app = uri("lib/app.py", other());
    open(app, slurp(other() / "lib/app.py"), "python");
    const auto defs = request("textDocument/definition", at(app, 3, 12)).result().elements();
    ASSERT_EQ(defs.size(), 1U);
    EXPECT_EQ(defs[0].require("uri").as_string(), uri("lib/greeting.py", other()));

    const auto main_ts = uri("src/main.ts");
    open(main_ts, slurp(repo() / "src/main.ts"), "typescript");
    const auto config = request("textDocument/definition", at(main_ts, 4, 18)).result().elements();
    ASSERT_EQ(config.size(), 1U);
    EXPECT_EQ(config[0].require("uri").as_string(), uri("src/config.ts"));
}

// The editor moves it, and nobody else says that the imports stay behind.
TEST_F(LspMultiRoot, AFileThatGoesToAnotherFolderIsNotFollowedAndThatIsSaid) {
    const auto r = request("workspace/willRenameFiles",
                           R"({"files":[{"oldUri":")" + uri("src/config.ts") + R"(","newUri":")" +
                               uri("lib/config.ts", other()) + R"("}]})");
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_TRUE(r.result().is_null());
    const auto said = log_.wait(
        [](const rpc::JsonValue& m) {
            const auto method = m.field("method");
            return method.present() && method.as_string() == "window/showMessage";
        },
        "a message");
    EXPECT_NE(said.find("src/config.ts leaves or enters a folder of the workspace"),
              std::string::npos)
        << said;
}

// Each folder has an index of its own, and neither says what the other's files mean.
class LspTwoFolders : public LspFixture {
protected:
    void SetUp() override {
        spit(shop() / "tsconfig.json", "{}\n");
        spit(shop() / "src/total.ts", "export function total() { return 1; }\n"
                                      "export function stow() { return 2; }\n");
        spit(desk() / "tsconfig.json", "{}\n");
        spit(desk() / "src/run.ts", "import { total } from '../../shop/src/total';\n"
                                    "export const run = total();\n"
                                    "export const stow = 1;\n");
        start(R"(["utf-16"])",
              {lsp::path_to_uri(fs::canonical(shop())), lsp::path_to_uri(fs::canonical(desk()))});
        settle_index();
        open(uri("src/total.ts", shop()), slurp(shop() / "src/total.ts"), "typescript");
    }

    fs::path shop() const { return scratch_.path() / "shop"; }

    fs::path desk() const { return scratch_.path() / "desk"; }

    Reply renamed(std::uint32_t line) {
        const auto place = at(uri("src/total.ts", shop()), line, 16);
        return request("textDocument/rename",
                       place.substr(0, place.size() - 1) + R"(,"newName":"fresh"})");
    }

    /// The edits of `src/run.ts` there: `0:9 fresh`.
    std::vector<std::string> written_in_desk(const Reply& r) const {
        std::vector<std::string> out;
        for (const auto& edit :
             r.result().require("changes").require(uri("src/run.ts", desk())).elements()) {
            const auto start = edit.require("range").require("start");
            out.push_back(std::to_string(start.require("line").as_uint32()) + ":" +
                          std::to_string(start.require("character").as_uint32()) + " " +
                          std::string(edit.require("newText").as_string()));
        }
        return out;
    }
};

// What the file does with it stays as it is.
TEST_F(LspTwoFolders, ARenameWritesTheImportOfAnotherFolder) {
    const Reply r = renamed(0);
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_EQ(changed(r), (std::set{uri("src/total.ts", shop()), uri("src/run.ts", desk())}));
    EXPECT_EQ(written_in_desk(r), (std::vector<std::string>{"0:9 fresh as total"}));
}

// It hands `total` on, and who takes it from there is not asked.
TEST_F(LspTwoFolders, ARenameWritesWhatAnotherFolderExportsAnew) {
    spit(desk() / "src/run.ts", "export { total } from '../../shop/src/total';\n");
    spit(desk() / "src/more.ts", "import { total } from './run';\nexport const more = total();\n");
    settle_index();
    const Reply r = renamed(0);
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_EQ(changed(r), (std::set{uri("src/total.ts", shop()), uri("src/run.ts", desk())}));
    EXPECT_EQ(written_in_desk(r), (std::vector<std::string>{"0:9 fresh as total"}));
}

// No statement says it: `const { total } = require(...)`.
TEST_F(LspTwoFolders, ARenameIsRefusedForWhatAnotherFolderRequires) {
    spit(desk() / "src/run.js", "const { total } = require('../../shop/src/total');\ntotal();\n");
    settle_index();
    const Reply r = renamed(0);
    EXPECT_NE(r.error(), 0);
    EXPECT_NE(r.message().find("desk/src/run.js:1"), std::string::npos) << r.message();
}

// `stow` of the other folder is its own.
TEST_F(LspTwoFolders, ARenameGoesOnWhereAnotherFolderHasTheNameForItself) {
    EXPECT_EQ(renamed(1).error(), 0) << renamed(1).message();
}

// A module of the same folder that has a `stow` of its own, and hands on the `total` of the other.
TEST_F(LspTwoFolders, AnImportTakesWhatItsModuleHasByTheName) {
    spit(shop() / "src/door.ts", "export { total } from './total';\n"
                                 "export function stow() { return 3; }\n");
    spit(desk() / "src/run.ts", "import { stow } from '../../shop/src/door';\n"
                                "export const run = stow();\n");
    settle_index();
    EXPECT_EQ(renamed(1).error(), 0) << renamed(1).message();
    spit(desk() / "src/run.ts", "import { total } from '../../shop/src/door';\n"
                                "export const run = total();\n");
    settle_index();
    const Reply r = renamed(0);
    EXPECT_NE(r.message().find("desk/src/run.ts:1"), std::string::npos) << r.message();
}

// `stow as total` takes `stow`, whatever this file calls it.
TEST_F(LspTwoFolders, AnImportTakesTheNameThatTheModuleHas) {
    spit(desk() / "src/run.ts", "import { stow as total } from '../../shop/src/total';\n"
                                "export const run = total();\n");
    settle_index();
    EXPECT_EQ(renamed(0).error(), 0) << renamed(0).message();
    const Reply r = renamed(1);
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_EQ(written_in_desk(r), (std::vector<std::string>{"0:9 fresh"}));
}

TEST_F(LspTwoFolders, ARenameWritesTheImportThatWasTypedInAnotherFolder) {
    const auto doc = uri("src/run.ts", desk());
    open(doc, slurp(desk() / "src/run.ts"), "typescript");
    notify("textDocument/didChange",
           R"({"textDocument":{"uri":")" + doc + R"(","version":2},"contentChanges":[{"text":)" +
               json_string("import { stow } from '../../shop/src/total';\nstow();\n") + "}]}");
    const Reply r = renamed(1);
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_EQ(written_in_desk(r), (std::vector<std::string>{"0:9 fresh as stow"}));
}

// What the editor shows of it nobody here knows any more: it may import the name.
TEST_F(LspTwoFolders, ARenameIsRefusedWhileATextOfAnotherFolderIsLost) {
    const auto doc = uri("src/run.ts", desk());
    open(doc, slurp(desk() / "src/run.ts"), "typescript");
    EXPECT_EQ(renamed(1).error(), 0) << renamed(1).message();
    notify("textDocument/didChange",
           R"({"textDocument":{"uri":")" + doc +
               R"(","version":null},"contentChanges":[{"range":{"start":)" + position(0, 0) +
               R"(,"end":)" + position(0, 0) +
               R"(},"text":"import { stow } from '../../shop/src/total';\n"}]})");
    EXPECT_EQ(renamed(1).error(), static_cast<std::int64_t>(rpc::ErrorCode::content_modified));
}

// The folder itself is what its index.ts is imported by.
TEST_F(LspTwoFolders, AnImportOfTheWholeFolderLeadsIntoIt) {
    const auto index = uri("index.ts", shop());
    const std::string text = "export function weigh() { return 3; }\n";
    spit(shop() / "index.ts", text);
    open(index, text, "typescript");
    const auto place = at(index, 0, 16);
    const auto rename = place.substr(0, place.size() - 1) + R"(,"newName":"fresh"})";
    for (const std::string spec : {"../../shop", "../../shop/"}) {
        spit(desk() / "src/run.ts",
             "import { weigh } from '" + spec + "';\nexport const run = weigh();\n");
        settle_index();
        const Reply r = request("textDocument/rename", rename);
        EXPECT_NE(r.message().find("desk/src/run.ts:1"), std::string::npos)
            << spec << ": " << r.message();
    }
}

#if !defined(_WIN32)
// What is in there may import the name, and no answer would say that it was not looked at.
TEST_F(LspTwoFolders, ARenameIsRefusedForWhatCannotBeReadInAnotherFolder) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root reads every directory";
    }
    fs::permissions(desk() / "src", fs::perms::none);
    settle_index();
    const Reply shut = renamed(0);
    fs::permissions(desk() / "src", fs::perms::owner_all);
    EXPECT_NE(shut.error(), 0);
    EXPECT_NE(shut.message().find("cannot be read, and may take the name from this folder (src/: "),
              std::string::npos)
        << shut.message();
    // The rename itself looks again: no event says that it can be read.
    EXPECT_EQ(written_in_desk(renamed(0)), (std::vector<std::string>{"0:9 fresh as total"}));
    EXPECT_EQ(renamed(1).error(), 0) << renamed(1).message();
}
#endif

TEST_F(LspMultiRoot, WorkspaceSymbolsSearchEveryFolder) {
    EXPECT_EQ(symbol_files("greet"),
              (std::set<std::string>{uri("lib/greeting.py", other()), uri("go/main.go")}));
}

TEST_F(LspMultiRoot, FoldersComeAndGo) {
    EXPECT_EQ(folder_count(), 2U);
    const std::string folder = lsp::path_to_uri(fs::canonical(other()));
    notify("workspace/didChangeWorkspaceFolders",
           R"({"event":{"added":[],"removed":[{"uri":")" + folder + R"(","name":"o"}]}})");
    ASSERT_EQ(folder_count(), 1U) << "a request sent after the change saw the folders before it";
    EXPECT_EQ(symbol_files("greeting").count(uri("lib/greeting.py", other())), 0U);
    notify("workspace/didChangeWorkspaceFolders",
           R"({"event":{"added":[{"uri":")" + folder + R"(","name":"o"}],"removed":[]}})");
    ASSERT_EQ(folder_count(), 2U);
    settle_index();
    EXPECT_EQ(symbol_files("greet").count(uri("lib/greeting.py", other())), 1U);
}

TEST_F(LspMultiRoot, AFolderThatDoesNotOpenIsItsOwnProblem) {
    const fs::path broken = scratch_.path() / "broken";
    const fs::path fine = scratch_.path() / "fine";
    fs::create_directories(broken / "ulsp.toml"); // a directory: it cannot be read
    spit(fine / "lib/welcome.py", "def welcome(name):\n    return name\n");
    notify("workspace/didChangeWorkspaceFolders",
           R"({"event":{"added":[{"uri":")" + lsp::path_to_uri(fs::canonical(broken)) +
               R"(","name":"b"},{"uri":")" + lsp::path_to_uri(fs::canonical(fine)) +
               R"(","name":"f"}],"removed":[]}})");
    const auto ms = std::chrono::milliseconds{settle_limit}.count();
    const Reply settled = request("ulsp/settle", R"({"timeoutMs":)" + std::to_string(ms) + "}");
    const auto folders = settled.result().require("folders").elements();
    ASSERT_EQ(folders.size(), 4U);
    EXPECT_FALSE(folders[2].require("finished").as_bool());
    const std::string problem(folders[2].require("problem").as_string());
    EXPECT_NE(problem.find("ulsp.toml"), std::string::npos) << problem;
    EXPECT_TRUE(folders[3].require("finished").as_bool());
    EXPECT_EQ(symbol_files("welcome").count(uri("lib/welcome.py", fine)), 1U);

    // Fixed under the editor, which says nothing of it: the next request opens the folder.
    fs::remove(broken / "ulsp.toml");
    spit(broken / "lib/mended.py", "def mended(name):\n    return name\n");
    settle_index();
    EXPECT_EQ(symbol_files("mended").count(uri("lib/mended.py", broken)), 1U);
}

// It answers from one folder, so what another one lacks takes nothing from it.
TEST_F(LspMultiRoot, ImpactIsRefusedForWhatItsOwnFolderLacksAlone) {
    const fs::path broken = scratch_.path() / "broken";
    fs::create_directories(broken / "ulsp.toml"); // a directory: it cannot be read
    const std::string folder = lsp::path_to_uri(fs::canonical(broken));
    notify("workspace/didChangeWorkspaceFolders",
           R"({"event":{"added":[{"uri":")" + folder + R"(","name":"b"}],"removed":[]}})");
    ASSERT_EQ(folder_count(), 3U);
    const Reply first = request("ulsp/impact", R"({"symbol":"parseConfig"})");
    ASSERT_EQ(first.error(), 0) << first.message();
    EXPECT_FALSE(first.result().require("items").elements().empty());
    // A document says which folder, whatever `folder` says beside it.
    const auto main_ts = uri("src/main.ts");
    open(main_ts, slurp(repo() / "src/main.ts"), "typescript");
    std::string named = at(main_ts, 4, 18);
    named.replace(named.rfind('}'), 1, R"(,"folder":")" + folder + "\"}");
    EXPECT_EQ(request("ulsp/impact", named).error(), 0);

    const Reply its_own =
        request("ulsp/impact", R"({"symbol":"parseConfig","folder":")" + folder + "\"}");
    EXPECT_NE(its_own.message().find("ulsp.toml"), std::string::npos) << its_own.message();
    const Reply nowhere = request("workspace/symbol", R"({"query":"zzyzxNowhere"})");
    EXPECT_EQ(nowhere.error(), -32801) << "it may be in the folder that did not open";
}

// An editor's user reads no `ulsp/status`: what is wrong with a folder is shown to them.
class LspProblems : public LspFixture {
protected:
    /// The `window/showMessage` of `type` so far whose text has `part`.
    std::size_t shown(std::string_view part, std::int64_t type) {
        return log_.count([&](const rpc::JsonValue& m) {
            const auto method = m.field("method");
            return method.present() && method.as_string() == "window/showMessage" &&
                   m.require("params").require("type").as_int() == type &&
                   m.require("params").require("message").as_string().find(part) !=
                       std::string_view::npos;
        });
    }

    /// The first request has the disk read; what is wrong then is shown before the second.
    void look_twice() {
        looks_.fetch_add(1);
        (void)request("ulsp/settle", "{}");
        (void)request("ulsp/settle", "{}");
    }

    std::size_t shown() { return shown("ulsp: ", error) + shown("ulsp: ", warning); }

    static constexpr std::int64_t error = 1;
    static constexpr std::int64_t warning = 2;
};

TEST_F(LspProblems, ABrokenUlspTomlIsShownOnceForEachEditOfIt) {
    start();
    settle_index();
    EXPECT_EQ(shown(), 0U);
    const fs::path settings = repo() / "ulsp.toml";
    const std::string broken = "[index]\nexclude = \"dist\"\n";
    spit(settings, broken);
    look_twice();
    EXPECT_EQ(shown("ulsp.toml", warning), 1U) << "the settings before it still hold";
    EXPECT_EQ(shown("(fix: ", warning), 1U);

    spit(settings, "[nonsense]\n");
    look_twice();
    EXPECT_EQ(shown("nonsense", warning), 1U);
    spit(settings, "[index]\nexclude = [\"dist\"]\n");
    look_twice();
    EXPECT_EQ(shown(), 2U) << "it is right now";
    spit(settings, broken);
    look_twice();
    EXPECT_EQ(shown(), 3U) << "broken again, the same way";
}

TEST_F(LspProblems, AFolderThatCannotBeOpenedSaysSoAtOnceAndNotWithEveryRequest) {
    spit(repo() / "ulsp.toml", "[nonsense]\n");
    start();
    (void)request("ulsp/status", "{}"); // answered after the folders are open
    (void)request("workspace/symbol", R"({"query":"parseConfig"})");
    (void)request("ulsp/status", "{}");
    EXPECT_EQ(shown("nonsense", error), 1U);
    EXPECT_EQ(shown(), 1U);
}

TEST_F(LspProblems, ALoadThatFailsAgainAndAgainIsShownOnce) {
    spit(repo() / "ulsp.lock", "garbage ][\n");
    start();
    for (int i = 0; i < 4; ++i) {
        (void)request("ulsp/settle", "{}"); // each tries again, and has failed when answered
    }
    (void)request("ulsp/status", "{}");
    EXPECT_EQ(shown("ulsp.lock", error), 1U);
    EXPECT_EQ(shown(), 1U);
}

// Its workspace is another client's then, or nobody's, and that one is unloaded.
TEST_F(LspMultiRoot, AFolderThatIsRemovedLetsGoOfItsWorkspace) {
    const auto host = registry_->find(other());
    ASSERT_TRUE(host);
    EXPECT_EQ(host->sessions(), 1U);
    notify("workspace/didChangeWorkspaceFolders", R"({"event":{"added":[],"removed":[{"uri":")" +
                                                      lsp::path_to_uri(fs::canonical(other())) +
                                                      R"(","name":"o"}]}})");
    ASSERT_EQ(folder_count(), 1U);
    EXPECT_EQ(host->sessions(), 0U);
    clock_.advance(registry_->options().grace);
    EXPECT_EQ(registry_->tick(true), 1U);
    EXPECT_FALSE(host->loaded());
    EXPECT_TRUE(registry_->find(repo())->loaded()) << "the folder that stayed";
}

// `cold` is a workspace that loads for the first time, and one whose first load failed.
TEST_F(LspFixture, AWorkspaceThatCouldNotLoadIsLoadedOnceItCan) {
    const auto loads = std::make_shared<std::atomic<int>>(0);
    on_load_ = [loads] { loads->fetch_add(1); };
    const fs::path lockfile = repo() / "ulsp.lock";
    spit(lockfile, "garbage ][\n");
    start();
    const Reply settled = request("ulsp/settle", "{}"); // its load has failed when this is answered
    const auto folder = settled.result().require("folders").elements().at(0);
    EXPECT_FALSE(folder.require("finished").as_bool());
    EXPECT_NE(folder.require("problem").as_string().find("ulsp.lock"), std::string_view::npos);

    fs::remove(lockfile);
    const std::string search = R"({"query":"parseConfig"})";
    // A first load is not waited for, and nobody knows yet that nothing is there.
    const Reply meanwhile = request("workspace/symbol", search);
    EXPECT_EQ(meanwhile.error(), -32801) << meanwhile.message(); // ContentModified
    EXPECT_NE(meanwhile.message().find("is not complete"), std::string::npos)
        << meanwhile.message();
    EXPECT_TRUE(wait_until([&] { return loads->load() == 1; })) << "nothing tried again";
    settle_index();
    EXPECT_FALSE(request("workspace/symbol", search).result().elements().empty());
    EXPECT_EQ(loads->load(), 1);
}

} // namespace
} // namespace ulsp::test
