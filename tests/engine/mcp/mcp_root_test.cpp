// A client started below the root of its repository: it asks the repository's index, is
// told which root the paths are relative to, and no second index is made of the part.
#include "../workspace/git_repository.hpp"
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

namespace fs = std::filesystem;

class EngineMcpRoot : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        const ulsp::test::GitRepository made(repo() / ".git", std::string(40, 'a'));
    }

    static std::string root_line(const fs::path& root) {
        return "\nroot: " + ulsp::core::path_to_utf8(fs::canonical(root)) + "\n";
    }
};

TEST_F(EngineMcpRoot, ASessionStartedBelowTheRootIsAboutTheRepository) {
    cwd_ = repo() / "src";
    start();
    const auto answer = call("search", R"({"query":"open_store"})");
    EXPECT_NE(answer.text.find("pkg/store.py:"), std::string::npos) << answer.text;
    EXPECT_NE(answer.text.find(root_line(repo())), std::string::npos) << answer.text;
    EXPECT_EQ(registry_->hosts().size(), 1U);
}

// A path in a call stays relative to where the client is (dz contract #1).
TEST_F(EngineMcpRoot, AProjectPathIsRelativeToWhereTheClientStarted) {
    cwd_ = repo() / "src";
    start();
    const auto named = call("search", R"({"query":"open_store","projectPath":".."})");
    EXPECT_NE(named.text.find("pkg/store.py:"), std::string::npos) << named.text;
    EXPECT_EQ(named.text.find("\nroot: "), std::string::npos) << named.text;
    const auto part = call("search", R"({"query":"open_store","projectPath":"."})");
    EXPECT_EQ(part.text.find("pkg/store.py:"), std::string::npos) << part.text;
}

TEST_F(EngineMcpRoot, ASessionStartedInTheRootNeedsNoTelling) {
    start();
    const auto answer = call("search", R"({"query":"open_store"})");
    EXPECT_EQ(answer.text.find("\nroot: "), std::string::npos) << answer.text;
}

} // namespace
