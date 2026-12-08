// Multi-root from day one (spec §11): every `workspaceFolders` entry gets its
// own index; a document resolves in the folder that contains it; workspace
// symbols search them all; folders come and go with didChangeWorkspaceFolders.
#include "lsp_fixture.hpp"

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

    /// Folder changes are notifications on their own lane: a later request
    /// may overtake one. Asks again until it shows (each ask is a round trip).
    bool folders_become(std::size_t count) {
        const auto until = std::chrono::steady_clock::now() + wait_limit;
        while (folder_count() != count) {
            if (std::chrono::steady_clock::now() > until) {
                return false;
            }
        }
        return true;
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
    ASSERT_TRUE(folders_become(1));
    EXPECT_EQ(symbol_files("greeting").count(uri("lib/greeting.py", other())), 0U);
    notify("workspace/didChangeWorkspaceFolders",
           R"({"event":{"added":[{"uri":")" + folder + R"(","name":"o"}],"removed":[]}})");
    ASSERT_TRUE(folders_become(2));
    settle_index();
    EXPECT_EQ(symbol_files("greet").count(uri("lib/greeting.py", other())), 1U);
}

} // namespace
} // namespace ulsp::test
