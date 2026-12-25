// Multi-root from day one (spec §11): every `workspaceFolders` entry gets its
// own index; a document resolves in the folder that contains it; workspace
// symbols search them all; folders come and go with didChangeWorkspaceFolders.
#include "../daemon/repo_fixture.hpp"
#include "lsp_fixture.hpp"

#include <atomic>
#include <memory>
#include <set>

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
