// Federation end to end (plan 101 slice 21, F9; ADR 0015): two repositories
// that import each other's package, both loaded by one server. `symbol
// {federated}` answers a symbol's uses across the repository boundary in both
// directions, by moniker; `search {federated}` finds the other's definitions.
// There is no merged graph: each answer joins two separate workspaces.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

namespace {

using ulsp::test::McpFixture;
using ulsp::test::spit;
namespace fs = std::filesystem;

class EngineMcpFederation : public McpFixture {
protected:
    void SetUp() override {
        // The SDK uses the app's `appVersion`; the app uses the SDK's client.
        spit(sdk() / "package.json", "{ \"name\": \"@acme/sdk\", \"version\": \"1.0.0\" }\n");
        spit(sdk() / "src/client.ts", "import { appVersion } from \"@acme/app/version\";\n\n"
                                      "export function createClient(url: string): string {\n"
                                      "  return url + appVersion();\n"
                                      "}\n\n"
                                      "export function unusedByTheApp(): number {\n"
                                      "  return 1;\n"
                                      "}\n");
        spit(app() / "package.json", "{ \"name\": \"@acme/app\" }\n");
        spit(app() / "version.ts", "export function appVersion(): string {\n"
                                   "  return \"1\";\n"
                                   "}\n");
        spit(app() / "src/main.ts", "import { createClient } from \"@acme/sdk\";\n"
                                    "import { parse } from \"some-other-package\";\n\n"
                                    "export function boot(): string {\n"
                                    "  parse();\n"
                                    "  return createClient(\"http://localhost\");\n"
                                    "}\n");
        start();
        // Neither was ever indexed: the first call for each loads it on demand.
        for (const auto& root : {sdk(), app()}) {
            const auto settled = call("settle", in_project(root, R"("timeout_ms":8000)"));
            ASSERT_FALSE(settled.is_error) << settled.text;
        }
    }

    // canonical(): Windows can hand the temp dir out as an 8.3 short name
    // (RUNNER~1), while the engine answers with the long form.
    fs::path sdk() const { return fs::canonical(scratch_.path()) / "sdk"; }

    fs::path app() const { return fs::canonical(scratch_.path()) / "app"; }

    /// The federated section of `text`: from its heading to the blank line.
    static std::string federated_part(const std::string& text) {
        const auto at = text.find("used from other workspaces (");
        if (at == std::string::npos) {
            return "";
        }
        const auto end = text.find("\n\n", at);
        return text.substr(at, end == std::string::npos ? end : end - at + 1);
    }
};

TEST_F(EngineMcpFederation, ASymbolListsItsUsesInTheRepositoryThatImportsIt) {
    const auto r = call("symbol", in_project(sdk(), R"("handle":"createClient","federated":true)"));
    ASSERT_FALSE(r.is_error) << r.text;
    EXPECT_NE(r.text.find("src/client.ts:3"), std::string::npos) << "its own definition\n"
                                                                 << r.text;
    EXPECT_EQ(federated_part(r.text), "used from other workspaces (@acme/sdk#createClient):\n"
                                      "- " +
                                          app().string() +
                                          "/src/main.ts:1 (import @acme/sdk)\n"
                                          "- " +
                                          app().string() + "/src/main.ts:6 (import @acme/sdk)\n")
        << r.text;
}

TEST_F(EngineMcpFederation, TheImportCycleAnswersInTheOtherDirectionToo) {
    // The app's symbol, used by the SDK through a path under the app's package.
    const auto r = call("symbol", in_project(app(), R"("handle":"appVersion","federated":true)"));
    ASSERT_FALSE(r.is_error) << r.text;
    EXPECT_EQ(federated_part(r.text), "used from other workspaces (@acme/app#appVersion):\n"
                                      "- " +
                                          sdk().string() +
                                          "/src/client.ts:1 (import @acme/app/version)\n"
                                          "- " +
                                          sdk().string() +
                                          "/src/client.ts:4 (import @acme/app/version)\n")
        << r.text;
}

TEST_F(EngineMcpFederation, ASymbolNobodyImportsSaysSoAndUnfederatedAnswersStayLocal) {
    const auto unused =
        call("symbol", in_project(sdk(), R"("handle":"unusedByTheApp","federated":true)"));
    ASSERT_FALSE(unused.is_error) << unused.text;
    EXPECT_EQ(federated_part(unused.text),
              "used from other workspaces (@acme/sdk#unusedByTheApp):\n"
              "(none in the loaded workspaces)\n")
        << unused.text;

    const auto local = call("symbol", in_project(sdk(), R"("handle":"createClient")"));
    ASSERT_FALSE(local.is_error) << local.text;
    EXPECT_EQ(local.text.find(app().string()), std::string::npos) << local.text;
    EXPECT_EQ(federated_part(local.text), "") << local.text;
}

TEST_F(EngineMcpFederation, SearchReachesTheOtherRepositorysDefinitions) {
    const auto r = call("search", in_project(app(), R"("query":"createClient","federated":true)"));
    ASSERT_FALSE(r.is_error) << r.text;
    const auto at = r.text.find("\n## workspace " + sdk().string() + "\n");
    ASSERT_NE(at, std::string::npos) << r.text;
    EXPECT_NE(r.text.find("createClient src/client.ts:3", at), std::string::npos) << r.text;
    // A client that reads the status alone must not take it for a miss.
    EXPECT_TRUE(r.text.starts_with("status: ok\nsummary: no symbols match \"createClient\" here; "
                                   "found in " +
                                   sdk().string() + "\n"))
        << r.text;

    // Its handle means nothing here: what comes next says which repository it is of.
    const auto next = r.next();
    ASSERT_EQ(next.size(), 1U) << r.text;
    EXPECT_EQ(next[0].tool, "symbol");
    const auto followed = call(next[0].tool, next[0].arguments);
    EXPECT_FALSE(followed.is_error) << followed.text;
    EXPECT_NE(followed.text.find("function createClient (src/client.ts:3"), std::string::npos)
        << followed.text;

    // Unfederated, the app does not define it.
    const auto own = call("search", in_project(app(), R"("query":"createClient")"));
    EXPECT_EQ(own.text.find("src/client.ts"), std::string::npos) << own.text;
    EXPECT_TRUE(own.text.starts_with("status: not_found\n")) << own.text;
    const auto nowhere = call("search", in_project(app(), R"("query":"zzyzx","federated":true)"));
    EXPECT_TRUE(nowhere.text.starts_with("status: not_found\n")) << nowhere.text;
    // A place in one of them is no mistake to the others.
    const auto there =
        call("search", in_project(app(), R"("query":"createClient","federated":true,"path":)" +
                                             ulsp::render::quote((sdk() / "src").string())));
    EXPECT_FALSE(there.is_error) << there.text;
    EXPECT_NE(there.text.find("createClient src/client.ts:3"), std::string::npos) << there.text;
}

// Each workspace had the whole 8 s once more: with three, an answer could take 24 s, and a
// client gives up after 10.
TEST_F(EngineMcpFederation, AllTheWorkspacesShareOneDeadline) {
    // Read for the first time by this call, and reading it takes all the time there is.
    const auto fresh = fs::path(scratch_.path()) / "fresh";
    spit(fresh / "package.json", "{ \"name\": \"@acme/fresh\" }\n");
    spit(fresh / "main.ts", "export function createFresh(): number {\n  return 1;\n}\n");
    on_extract_ = [this] { harness_.clock.advance(std::chrono::seconds{9}); };
    const auto found =
        call("search", in_project(fresh, R"("query":"createFresh","federated":true)"));
    ASSERT_FALSE(found.is_error) << found.text;
    EXPECT_NE(found.text.find("createFresh main.ts:1"), std::string::npos) << found.text;
    EXPECT_NE(found.text.find("\n## workspace " + sdk().string() +
                              "\n(not asked: the deadline passed)\n"),
              std::string::npos)
        << found.text;
    EXPECT_NE(found.text.find("status: partial\n"), std::string::npos) << found.text;
    EXPECT_NE(found.text.find("retry_after: 1s"), std::string::npos) << found.text;

    // With time again, the same call has them all.
    on_extract_ = nullptr;
    const auto again =
        call("search", in_project(fresh, R"("query":"createFresh","federated":true)"));
    EXPECT_NE(again.text.find("status: ok\n"), std::string::npos) << again.text;
    EXPECT_EQ(again.text.find("not asked"), std::string::npos) << again.text;
}

} // namespace
