#include "engine/core/error.hpp"
#include "engine/install/plugin_source.hpp"

#include <gtest/gtest.h>

namespace ulsp::install {
namespace {

std::string error_of(std::string_view argument) {
    try {
        (void)parse_plugin_source(argument);
    } catch (const core::ConfigError& e) {
        return e.what();
    }
    ADD_FAILURE() << "parsed without error: " << argument;
    return {};
}

TEST(EngineInstallPluginSource, SplitsTheRefOffTheUrl) {
    PluginSource source = parse_plugin_source("https://github.com/o/toy-lang");
    EXPECT_EQ(source.git, "https://github.com/o/toy-lang");
    EXPECT_EQ(source.ref, "HEAD");

    source = parse_plugin_source("https://github.com/o/toy-lang.git@v1.2.0");
    EXPECT_EQ(source.git, "https://github.com/o/toy-lang.git");
    EXPECT_EQ(source.ref, "v1.2.0");

    source = parse_plugin_source("https://codeberg.org/o/r@feature/x+1");
    EXPECT_EQ(source.git, "https://codeberg.org/o/r");
    EXPECT_EQ(source.ref, "feature/x+1");

    source = parse_plugin_source("http://127.0.0.1:8080/o/r@" + std::string(40, 'a'));
    EXPECT_EQ(source.git, "http://127.0.0.1:8080/o/r");
    EXPECT_EQ(source.ref, std::string(40, 'a'));
}

TEST(EngineInstallPluginSource, RefusesWhatCannotBeCheckedIn) {
    EXPECT_EQ(error_of("git@github.com:o/r.git"),
              "config error at ulsp plugin install: '<redacted>' is not a repository "
              "URL (fix: write https://<host>/<owner>/<repo>, optionally followed by @<ref>)");
    EXPECT_NE(error_of("https://github.com").find("is not a repository URL"), std::string::npos);
    EXPECT_NE(error_of("https://github.com/").find("is not a repository URL"), std::string::npos);
    for (const std::string_view argument :
         {"https://user:token@github.com/o/r", "http://example.com/o/r", "ssh://github.com/o/r",
          "https://github.com/o/r?token=1", "file:///tmp/r"}) {
        EXPECT_NE(error_of(argument).find("is not an https repository URL ulsp.lock can hold"),
                  std::string::npos)
            << argument;
    }
    for (const std::string_view argument :
         {"https://github.com/o/r@", "https://github.com/o/r@v1 x", "https://github.com/o/r@../x",
          "https://github.com/o/r@a@b", "https://github.com/o/r@-x"}) {
        EXPECT_NE(error_of(argument).find("names a ref that is not a ref name"), std::string::npos)
            << argument;
    }
}

TEST(EngineInstallPluginSource, ARefusedArgumentIsEchoedWithoutItsSecrets) {
    for (const std::string_view argument :
         {"https://user:s3cret@github.com/o/r", "https://github.com/o/r?token=s3cret",
          "https://s3cret@github.com/o/r@v1", "https://github.com/o/r@v1?token=s3cret",
          "s3cret@github.com:o/r.git", "https://user:s3cret@github.com",
          // A password holding ? / # or @ moves the delimiter a parser would look for.
          "https://user:s3?cret@github.com/o/r", "https://user:s3cret/x@github.com/o/r",
          "https://user:s3#cret@github.com/o/r", "https://user:s3@cret/x@github.com/o/r",
          "https://s3_cret/x@github.com/o/r", "s3?cret@github.com:o/r.git"}) {
        const std::string error = error_of(argument);
        EXPECT_EQ(error.find("s3cret"), std::string::npos) << error;
        EXPECT_NE(error.find("<redacted>"), std::string::npos) << error;
    }
}

TEST(EngineInstallPluginSource, OneRepositoryHasOneKeyHoweverItsUrlIsSpelled) {
    const std::string key = repository_key("https://github.com/o/toy");
    EXPECT_EQ(key, "https://github.com/o/toy");
    for (const std::string_view spelling :
         {"https://github.com/o/toy.git", "https://github.com/o/toy/",
          "https://github.com/o/toy.git/", "https://GitHub.COM/o/toy",
          "HTTPS://github.com/o/toy.git"}) {
        EXPECT_EQ(repository_key(spelling), key) << spelling;
    }
    // The path keeps its case and its port: those are other repositories.
    EXPECT_NE(repository_key("https://github.com/O/toy"), key);
    EXPECT_NE(repository_key("https://github.com/o/toy2"), key);
    EXPECT_EQ(repository_key("http://LOCALHOST:8080/o/Toy.git"), "http://localhost:8080/o/Toy");
}

TEST(EngineInstallPluginSource, ArchiveUrlIsTheForgesOwnTarball) {
    EXPECT_EQ(archive_url("https://github.com/o/toy", "v1.2.0"),
              "https://github.com/o/toy/archive/v1.2.0.tar.gz");
    EXPECT_EQ(archive_url("https://github.com/o/toy.git", "HEAD"),
              "https://github.com/o/toy/archive/HEAD.tar.gz");
    EXPECT_EQ(archive_url("https://codeberg.org/o/toy/", "feature/x"),
              "https://codeberg.org/o/toy/archive/feature/x.tar.gz");
    EXPECT_EQ(archive_url("http://127.0.0.1:8080/o/toy", std::string(40, 'a')),
              "http://127.0.0.1:8080/o/toy/archive/" + std::string(40, 'a') + ".tar.gz");
    EXPECT_EQ(archive_url("https://gitlab.com/group/sub/toy.git", "feature/x"),
              "https://gitlab.com/group/sub/toy/-/archive/feature/x/toy-feature-x.tar.gz");
    // Hosts are matched as `repository_key` spells them, whatever case was typed.
    EXPECT_EQ(archive_url("https://GitLab.com/group/toy.git", "v1"),
              "https://gitlab.com/group/toy/-/archive/v1/toy-v1.tar.gz");
    EXPECT_EQ(archive_url("https://GITLAB.Example.org/o/Toy/", "v1"),
              "https://gitlab.example.org/o/Toy/-/archive/v1/Toy-v1.tar.gz");
    EXPECT_EQ(archive_url("https://GitHub.com/o/Toy", "v1"),
              "https://github.com/o/Toy/archive/v1.tar.gz");
    EXPECT_EQ(archive_url("https://gitlab.example.org/o/toy", "v1"),
              "https://gitlab.example.org/o/toy/-/archive/v1/toy-v1.tar.gz");
}

} // namespace
} // namespace ulsp::install
