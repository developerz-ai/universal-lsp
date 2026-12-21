// An installed plugin served end to end (ADR 0018 amendment, issue #357): toy-lang
// (tests/engine/plugin/fixtures/toy-lang, a made-up language on the Lua grammar
// whose `@x` imports resolve through a Lua callback) is installed into a scratch
// workspace by `ulsp plugin install`'s own code from a fake forge, then asked
// through a real LSP session. Then ulsp.lock moves to v2 under the running
// session: a document opened before anything else follows it is v2's, an open
// one keeps answering from the languages it was parsed with until reparsed, the
// index moves to v2 too, and a file only v2 claims, already on disk and in the
// checkpoint with no language, is extracted.
#include "../install/plugin_archive_fixture.hpp"
#include "engine/cache/location.hpp"
#include "engine/install/plugin_source.hpp"
#include "engine/session/workspace_languages.hpp"
#include "lsp_fixture.hpp"

#include <set>

namespace ulsp::test {
namespace {

const fs::path toy_dir = fs::path(ULSP_PLUGIN_FIXTURES) / "toy-lang";
const std::string toy_git = "https://forge.example/o/toy-lang";

/// toy-lang's files, resolving `@x` to pkg/x.toy (vendor/ is ignored by
/// default); v2 resolves it to lib/x.toy and also claims `.tl`.
Files toy_files(bool v2) {
    Files out;
    for (const char* path : {"plugin.lua", "queries/tags.scm", "queries/facts.scm"}) {
        std::string text = slurp(toy_dir / path);
        const auto swap = [&text](const std::string& from, const std::string& to) {
            const auto at = text.find(from);
            ASSERT_NE(at, std::string::npos) << from;
            text.replace(at, from.size(), to);
        };
        if (std::string_view(path) == "plugin.lua") {
            swap("\"vendor/\"", v2 ? "\"lib/\"" : "\"pkg/\"");
        }
        if (v2 && std::string_view(path) == "plugin.lua") {
            swap("version = \"1.2.3\"", "version = \"2.0.0\"");
            swap("\".toy.txt\" }", "\".toy.txt\", \".tl\" }");
        }
        out.emplace_back(path, std::move(text));
    }
    return out;
}

class LspInstalledPlugin : public LspFixture {
protected:
    LspInstalledPlugin() {
        forge_.routes[toy_git + "/archive/v1.tar.gz"] =
            forge_archive(std::string(40, '1'), toy_files(false));
        forge_.routes[toy_git + "/archive/v2.tar.gz"] =
            forge_archive(std::string(40, '2'), toy_files(true));
        spit(repo() / "main.toy", "use(\"@greet\")\nfunction main() hello() end\n");
        spit(repo() / "pkg/greet.toy", "function hello() end\n");
        spit(repo() / "second.toy", "use(\"@greet\")\nfunction second() hello() end\n");
        spit(repo() / "lib/greet.toy", "function hello() end\n");
        spit(repo() / "shout.tl", "function shout() end\n");
        spit(other() / "plain.toy", "function nowhere() end\n");
    }

    fs::path other() const { return scratch_.path() / "other"; }

    /// `ulsp plugin install <git>@<ref> --root repo`, minus the network.
    std::string install(const std::string& ref) {
        const install::PluginEnv env{repo(), cache::plugin_store(cache_env()), forge_.fetch(),
                                     options()};
        return install::install_plugin(env, install::parse_plugin_source(toy_git + "@" + ref));
    }

    std::vector<std::string> symbols(const std::string& doc_uri) {
        const Reply r = request("textDocument/documentSymbol",
                                R"({"textDocument":{"uri":")" + doc_uri + R"("}})");
        EXPECT_EQ(r.error(), 0) << r.message();
        std::vector<std::string> names;
        if (r.result().is_array()) {
            for (const auto& s : r.result().elements()) {
                names.emplace_back(s.require("name").as_string());
            }
        }
        return names;
    }

    std::set<std::string> definitions(const std::string& doc_uri, std::uint32_t line,
                                      std::uint32_t character) {
        const Reply r = request("textDocument/definition", at(doc_uri, line, character));
        EXPECT_EQ(r.error(), 0) << r.message();
        std::set<std::string> uris;
        for (const auto& d : r.result().elements()) {
            uris.emplace(d.require("uri").as_string());
        }
        return uris;
    }

    /// Who calls the function defined on line 0 of `relative`: the index's edges.
    std::set<std::string> callers(const std::string& relative) {
        const Reply r =
            request("textDocument/references", R"({"textDocument":{"uri":")" + uri(relative) +
                                                   R"("},"position":)" + position(0, 9) +
                                                   R"(,"context":{"includeDeclaration":false}})");
        EXPECT_EQ(r.error(), 0) << r.message();
        std::set<std::string> uris;
        for (const auto& l : r.result().elements()) {
            uris.emplace(l.require("uri").as_string());
        }
        return uris;
    }

    std::set<std::string> workspace_symbol(const std::string& query) {
        std::set<std::string> files;
        for (const auto& hit :
             request("workspace/symbol", R"({"query":")" + query + R"("})").result().elements()) {
            files.emplace(hit.require("location").require("uri").as_string());
        }
        return files;
    }

    FakeForge forge_;
};

TEST_F(LspInstalledPlugin, AnInstalledLanguageAnswersAndFollowsTheLockfile) {
    ASSERT_NE(install("v1").find("toy-lang"), std::string::npos);
    start(R"(["utf-16"])",
          {lsp::path_to_uri(fs::canonical(repo())), lsp::path_to_uri(fs::canonical(other()))});
    settle_index();

    // Definitions across files, through the plugin's Lua resolver (`@greet`).
    const std::string main_toy = uri("main.toy");
    open(main_toy, slurp(repo() / "main.toy"));
    EXPECT_EQ(symbols(main_toy), std::vector<std::string>{"main"});
    EXPECT_EQ(definitions(main_toy, 1, 17), std::set<std::string>{uri("pkg/greet.toy")});
    EXPECT_EQ(callers("pkg/greet.toy"), (std::set<std::string>{main_toy, uri("second.toy")}));
    EXPECT_TRUE(callers("lib/greet.toy").empty());
    EXPECT_EQ(workspace_symbol("hello"),
              (std::set<std::string>{uri("pkg/greet.toy"), uri("lib/greet.toy")}));

    // Per folder: the other one pins nothing, so its .toy file is plain text.
    const std::string plain = uri("plain.toy", other());
    open(plain, slurp(other() / "plain.toy"));
    EXPECT_TRUE(symbols(plain).empty());
    EXPECT_TRUE(workspace_symbol("nowhere").empty());
    // v1 claims no .tl file.
    EXPECT_TRUE(workspace_symbol("shout").empty());
    const std::string before = uri("before.tl");
    open(before, "function early() end\n");
    EXPECT_TRUE(symbols(before).empty());

    // ulsp.lock moves to v2 under the running session, and the first thing to
    // follow is a document. The workspace is evicted first: an evicted host runs
    // no thread, so no settle and no idle tick can see the new lockfile before
    // the document's own language detection does.
    std::shared_ptr<session::WorkspaceHost> host;
    if (registry_) {
        host = registry_->find(fs::canonical(repo()));
    }
    ASSERT_NE(host, nullptr);
    host->evict().get();
    ASSERT_EQ(host->status().state, session::HostState::evicted);
    ASSERT_NE(install("v2").find("toy-lang"), std::string::npos);
    const std::string after = uri("after.tl");
    open(after, "function late() end\n");
    EXPECT_EQ(symbols(after), std::vector<std::string>{"late"});
    // A save reparses with the folder's languages as they are now.
    notify("textDocument/didSave", R"({"textDocument":{"uri":")" + before + R"("}})");
    EXPECT_EQ(symbols(before), std::vector<std::string>{"early"});
    // The open documents keep the languages they were parsed with until reparsed:
    // v1's toy still answers for main.toy.
    EXPECT_EQ(symbols(main_toy), std::vector<std::string>{"main"});
    settle_index();

    // The index is v2's although a document took v2 first: `@greet` is
    // lib/greet.toy now, and shout.tl, on disk all along and in the checkpoint
    // with no language, is extracted at last.
    EXPECT_EQ(callers("lib/greet.toy"), (std::set<std::string>{main_toy, uri("second.toy")}));
    EXPECT_TRUE(callers("pkg/greet.toy").empty());
    EXPECT_EQ(workspace_symbol("shout"), std::set<std::string>{uri("shout.tl")});
    EXPECT_EQ(definitions(main_toy, 1, 17), std::set<std::string>{uri("lib/greet.toy")});
    notify("textDocument/didSave", R"({"textDocument":{"uri":")" + main_toy + R"("}})");
    EXPECT_EQ(definitions(main_toy, 1, 17), std::set<std::string>{uri("lib/greet.toy")});
}

// A pin the store lacks fails the folder loudly, naming the fix: never an index
// that silently has no such language.
TEST_F(LspInstalledPlugin, APinTheStoreLacksIsTheFoldersErrorNamingTheFix) {
    ASSERT_NE(install("v1").find("toy-lang"), std::string::npos);
    fs::remove_all(cache::plugin_store(cache_env()));
    start();
    const Reply r = request("ulsp/settle", R"({"timeoutMs":60000})");
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_FALSE(r.result().require("settled").as_bool());
    const auto folders = r.result().require("folders").elements();
    ASSERT_EQ(folders.size(), 1U);
    const std::string problem(folders[0].require("problem").as_string());
    EXPECT_NE(problem.find("ulsp plugin install"), std::string::npos) << problem;
}

TEST(EngineWorkspaceLanguages, AReplacedLockfileMakesANewRegistryOnlyWhenItsBytesMoved) {
    TempDir scratch;
    const fs::path root = scratch.path() / "w";
    const fs::path store = scratch.path() / "store";
    fs::create_directories(root);
    const auto& base = analysis::parse::LanguageRegistry::builtin();
    session::WorkspaceLanguages languages(
        root, store, [&base]() -> const analysis::parse::LanguageRegistry& { return base; });
    const auto none = languages.current();
    EXPECT_EQ(none.get(), &base) << "no lockfile: the official languages themselves";
    EXPECT_EQ(languages.current(), none);

    FakeForge forge;
    forge.routes[toy_git + "/archive/v1.tar.gz"] =
        forge_archive(std::string(40, '1'), toy_files(false));
    const install::PluginEnv env{root, store, forge.fetch(), options()};
    (void)install::install_plugin(env, install::parse_plugin_source(toy_git + "@v1"));
    const auto toy = languages.current();
    ASSERT_NE(toy, none) << "the next call after the install sees it: no tick needed";
    ASSERT_NE(toy->find("toy"), nullptr);
    EXPECT_EQ(none->find("toy"), nullptr) << "the old registry is untouched, and alive";

    const std::string lock = slurp(root / "ulsp.lock");
    fs::remove(root / "ulsp.lock");
    spit(root / "ulsp.lock", lock); // another file, the same bytes
    EXPECT_EQ(languages.current(), toy);

    fs::remove_all(store);
    spit(root / "ulsp.lock", lock + "\n");
    EXPECT_THROW((void)languages.current(), core::PluginError);
    EXPECT_THROW((void)languages.current(), core::PluginError) << "no answer from stale languages";
}

} // namespace
} // namespace ulsp::test
