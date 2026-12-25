#include "engine/update/release.hpp"

#include <gtest/gtest.h>

namespace {

using ulsp::update::Channel;
using ulsp::update::parse_releases;
using ulsp::update::parse_version;
using ulsp::update::select_release;
using ulsp::update::Version;

Version v(std::string_view text) {
    return parse_version(text).value();
}

TEST(EngineUpdateVersion, ParsesAndPrints) {
    EXPECT_EQ(v("v1.2.3").to_string(), "1.2.3");
    EXPECT_EQ(v("0.1.0-beta.2").to_string(), "0.1.0-beta.2");
    for (const char* bad : {"1.2", "1.2.3.4", "01.2.3", "1.2.x", "v", "", "1.2.3-", "1.2.3-a..b",
                            "1.2.3-01", "1.2.3+build", "1.2.3-a_b"}) {
        EXPECT_FALSE(parse_version(bad)) << bad;
    }
}

TEST(EngineUpdateVersion, OrdersBySemverPrecedence) {
    // The SemVer 2.0.0 §11 example chain.
    const char* chain[] = {"1.0.0-alpha", "1.0.0-alpha.1", "1.0.0-alpha.beta",
                           "1.0.0-beta",  "1.0.0-beta.2",  "1.0.0-beta.11",
                           "1.0.0-rc.1",  "1.0.0",         "1.0.1",
                           "1.1.0",       "2.0.0"};
    for (std::size_t i = 0; i + 1 < std::size(chain); ++i) {
        EXPECT_LT(v(chain[i]), v(chain[i + 1])) << chain[i] << " < " << chain[i + 1];
    }
    EXPECT_EQ(v("v1.0.0"), v("1.0.0"));
    EXPECT_GT(v("0.10.0"), v("0.9.9"));
}

constexpr std::string_view kList = R"([
  {"tag_name": "graph-lite-v9.0.0", "draft": false, "prerelease": false, "assets": []},
  {"tag_name": "v0.3.0-beta.1", "draft": false, "prerelease": true,
   "assets": [{"name": "SHA256SUMS", "browser_download_url": "https://x/b"}]},
  {"tag_name": "v0.4.0", "draft": true, "prerelease": false, "assets": []},
  {"tag_name": "v0.2.0", "draft": false, "prerelease": false,
   "assets": [{"name": "SHA256SUMS", "browser_download_url": "https://x/s"}]},
  {"tag_name": "v0.1.0", "draft": false, "prerelease": false, "assets": []}
])";

TEST(EngineUpdateRelease, DropsDraftsAndNonEngineTags) {
    const auto releases = parse_releases(kList);
    ASSERT_TRUE(releases);
    ASSERT_EQ(releases.value().size(), 3U);
    EXPECT_EQ(releases.value()[1].assets.at("SHA256SUMS"), "https://x/s");
}

TEST(EngineUpdateRelease, SaysWhenItWasPublishedOrThatItIsNotKnown) {
    const auto releases = parse_releases(R"([
      {"tag_name": "v1.3.0", "published_at": "2026-12-25T06:30:00Z", "assets": []},
      {"tag_name": "v1.2.0", "published_at": null, "assets": []},
      {"tag_name": "v1.1.0", "published_at": "yesterday", "assets": []},
      {"tag_name": "v1.0.0", "assets": []}
    ])");
    ASSERT_TRUE(releases);
    ASSERT_EQ(releases.value().size(), 4U);
    EXPECT_EQ(releases.value()[0].published, ulsp::update::parse_utc("2026-12-25T06:30:00Z"));
    EXPECT_TRUE(releases.value()[0].published);
    for (std::size_t i = 1; i < 4; ++i) {
        EXPECT_FALSE(releases.value()[i].published) << i;
    }
}

TEST(EngineUpdateRelease, ChannelsPickTheNewestAllowedRelease) {
    const auto releases = parse_releases(kList).value();
    EXPECT_EQ(select_release(releases, Channel::stable, {}).value().tag, "v0.2.0");
    EXPECT_EQ(select_release(releases, Channel::beta, {}).value().tag, "v0.3.0-beta.1");
    EXPECT_EQ(select_release(releases, Channel::stable, v("0.1.0")).value().tag, "v0.1.0");
}

TEST(EngineUpdateRelease, NothingSelectableIsAnErrorNamingWhy) {
    const auto none = select_release({}, Channel::stable, {});
    ASSERT_FALSE(none);
    EXPECT_NE(std::string(none.error().what()).find("no stable release"), std::string::npos);
    const auto pinned = select_release(parse_releases(kList).value(), Channel::stable, v("9.9.9"));
    ASSERT_FALSE(pinned);
    EXPECT_NE(std::string(pinned.error().what()).find("v9.9.9"), std::string::npos);
}

TEST(EngineUpdateRelease, ParsesASingleReleaseObject) {
    const auto releases = parse_releases(R"({"tag_name": "v1.0.0", "assets": []})");
    ASSERT_TRUE(releases);
    ASSERT_EQ(releases.value().size(), 1U);
    EXPECT_EQ(releases.value()[0].version, v("1.0.0"));
}

TEST(EngineUpdateRelease, RefusesMalformedDocuments) {
    EXPECT_FALSE(parse_releases("not json"));
    EXPECT_FALSE(parse_releases("42"));
    EXPECT_FALSE(parse_releases(R"([{"name": "no tag"}])"));
    EXPECT_FALSE(parse_releases(R"([{"tag_name": "v1.0.0", "assets": [{"name": "x"}]}])"));
}

} // namespace
