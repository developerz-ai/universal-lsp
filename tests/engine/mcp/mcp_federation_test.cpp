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
            const auto settled = call("settle", args(root, R"("timeout_ms":8000)"));
            ASSERT_FALSE(settled.is_error) << settled.text;
        }
    }

    // canonical(): Windows can hand the temp dir out as an 8.3 short name
    // (RUNNER~1), while the engine answers with the long form.
    fs::path sdk() const { return fs::canonical(scratch_.path()) / "sdk"; }

    fs::path app() const { return fs::canonical(scratch_.path()) / "app"; }

    static std::string args(const fs::path& root, const std::string& rest) {
        // A Windows path carries backslashes: escape them, as JSON requires.
        std::string path;
        for (const char c : root.string()) {
            if (c == '\\' || c == '"') {
                path += '\\';
            }
            path += c;
        }
        return "{" + rest + R"(,"projectPath":")" + path + "\"}";
    }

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
    const auto r = call("symbol", args(sdk(), R"("name":"createClient","federated":true)"));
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
    const auto r = call("symbol", args(app(), R"("name":"appVersion","federated":true)"));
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
    const auto unused = call("symbol", args(sdk(), R"("name":"unusedByTheApp","federated":true)"));
    ASSERT_FALSE(unused.is_error) << unused.text;
    EXPECT_EQ(federated_part(unused.text),
              "used from other workspaces (@acme/sdk#unusedByTheApp):\n"
              "(none in the loaded workspaces)\n")
        << unused.text;

    const auto local = call("symbol", args(sdk(), R"("name":"createClient")"));
    ASSERT_FALSE(local.is_error) << local.text;
    EXPECT_EQ(local.text.find(app().string()), std::string::npos) << local.text;
    EXPECT_EQ(federated_part(local.text), "") << local.text;
}

TEST_F(EngineMcpFederation, SearchReachesTheOtherRepositorysDefinitions) {
    const auto r = call("search", args(app(), R"("query":"createClient","federated":true)"));
    ASSERT_FALSE(r.is_error) << r.text;
    const auto at = r.text.find("\n## workspace " + sdk().string() + "\n");
    ASSERT_NE(at, std::string::npos) << r.text;
    EXPECT_NE(r.text.find("createClient src/client.ts:3", at), std::string::npos) << r.text;

    // Unfederated, the app does not define it.
    const auto own = call("search", args(app(), R"("query":"createClient")"));
    EXPECT_EQ(own.text.find("src/client.ts"), std::string::npos) << own.text;
}

} // namespace
