// The HTTP client and the whole self-update flow against a loopback fixture
// server: metadata → signature → checksum → archive → replace → rollback.
#include "engine/update/http.hpp"
#include "engine/update/install_location.hpp"
#include "engine/update/replace.hpp"
#include "engine/update/self_update.hpp"
#include "fixture_server.hpp"
#include "release_builder.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>

namespace {

namespace fs = std::filesystem;
using ulsp::core::ErrorCode;
using ulsp::test::FixtureServer;
using ulsp::test::Route;
using ulsp::update::http_get;
using ulsp::update::HttpOptions;
using ulsp::update::UpdateOutcome;

HttpOptions quick() {
    HttpOptions options;
    options.timeout = std::chrono::milliseconds{5000};
    return options;
}

TEST(EngineUpdateHttp, ReadsContentLengthAndChunkedBodies) {
    FixtureServer server;
    const std::string big(100000, 'z');
    server.set("/plain", Route{200, "hello", {}, {}, {}});
    server.set("/chunked", Route{200, big, {}, 777, {}});
    const auto plain = http_get(server.url("/plain"), quick());
    ASSERT_TRUE(plain) << plain.error().what();
    EXPECT_EQ(plain.value().status, 200);
    EXPECT_EQ(plain.value().body, "hello");
    const auto chunked = http_get(server.url("/chunked"), quick());
    ASSERT_TRUE(chunked) << chunked.error().what();
    EXPECT_EQ(chunked.value().body, big);
}

TEST(EngineUpdateHttp, FollowsRedirectsAndReturnsErrorStatuses) {
    FixtureServer server;
    server.set("/a", Route{302, "", {{"Location", "/b"}}, {}, {}});
    server.set("/b", Route{301, "", {{"Location", server.url("/c")}}, {}, {}});
    server.set("/c", Route{200, "landed", {}, {}, {}});
    const auto followed = http_get(server.url("/a"), quick());
    ASSERT_TRUE(followed) << followed.error().what();
    EXPECT_EQ(followed.value().body, "landed");
    EXPECT_EQ(followed.value().url, server.url("/c"));
    const auto missing = http_get(server.url("/nope"), quick());
    ASSERT_TRUE(missing);
    EXPECT_EQ(missing.value().status, 404);
}

TEST(EngineUpdateHttp, RefusesLoopsTruncationAndOversize) {
    FixtureServer server;
    server.set("/loop", Route{302, "", {{"Location", "/loop"}}, {}, {}});
    server.set("/cut", Route{200, std::string(5000, 'a'), {}, {}, 100});
    server.set("/big", Route{200, std::string(5000, 'a'), {}, {}, {}});
    EXPECT_FALSE(http_get(server.url("/loop"), quick()));
    const auto cut = http_get(server.url("/cut"), quick());
    ASSERT_FALSE(cut);
    EXPECT_NE(std::string(cut.error().what()).find("100 of 5000"), std::string::npos);
    HttpOptions small = quick();
    small.max_body = 1000;
    EXPECT_FALSE(http_get(server.url("/big"), small));
}

TEST(EngineUpdateHttp, ConnectionRefusedIsAnIoError) {
    std::string url;
    {
        const FixtureServer gone;
        url = gone.url("/x");
    }
    const auto result = http_get(url, quick());
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code(), ErrorCode::io);
}

std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

/// A fake GitHub: one release, v0.0.2, with this platform's tarball.
class UpdateFlow : public ::testing::Test {
protected:
    void SetUp() override {
        dir_ = fs::temp_directory_path() /
               ("ulsp-self-update-" +
                std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
        fs::remove_all(dir_);
        fs::create_directories(dir_);
        target_ = dir_ / "ulsp";
        std::ofstream(target_, std::ios::binary) << "OLD-BINARY";
        publish(tarball("NEW-BINARY"), signer_);
    }

    void TearDown() override { fs::remove_all(dir_); }

    std::string tarball_name() const {
        return "ulsp-" + std::string(ulsp::update::release_target()) + ".tar.gz";
    }

    std::string tarball(const std::string& binary) const {
        const std::string member = "ulsp-" + std::string(ulsp::update::release_target()) + "/" +
                                   std::string(ulsp::update::executable_name());
        return ulsp::test::gzip_stored(ulsp::test::tar_of({{member, binary}}));
    }

    /// Serves `archive`, SHA256SUMS over `sums_archive` (default: the same), signed by `by`.
    void publish(const std::string& archive, const ulsp::test::TestSigner& by,
                 const std::string& sums_archive = {}) {
        const std::string sums =
            ulsp::update::sha256_hex(sums_archive.empty() ? archive : sums_archive) + "  " +
            tarball_name() + "\n";
        server_.set("/dl/" + tarball_name(), Route{200, archive, {}, {}, {}});
        server_.set("/dl/SHA256SUMS", Route{200, sums, {}, {}, {}});
        server_.set("/dl/SHA256SUMS.minisig", Route{200, by.sign(sums, "timestamp:1"), {}, {}, {}});
        const std::string list = R"([{"tag_name": "v0.0.2", "prerelease": false, "assets": [)" +
                                 asset(tarball_name()) + "," + asset("SHA256SUMS") + "," +
                                 asset("SHA256SUMS.minisig") + "]}]";
        server_.set("/repos/o/r/releases?per_page=100", Route{200, list, {}, {}, {}});
    }

    std::string asset(const std::string& name) const {
        return R"({"name": ")" + name + R"(", "browser_download_url": ")" +
               server_.url("/dl/" + name) + R"("})";
    }

    ulsp::update::UpdateRequest request() const {
        ulsp::update::UpdateRequest r;
        r.api = server_.url("/repos/o/r");
        r.target = target_;
        r.current = *ulsp::update::parse_version("0.0.1");
        r.key = signer_.key();
        r.release_target = std::string(ulsp::update::release_target());
        r.http = quick();
        return r;
    }

    int tarball_hits() const { return server_.hits("/dl/" + tarball_name()); }

    FixtureServer server_;
    ulsp::test::TestSigner signer_{7};
    fs::path dir_;
    fs::path target_;
    std::ostringstream log_;
};

TEST_F(UpdateFlow, CheckReportsWithoutDownloading) {
    auto r = request();
    r.check_only = true;
    const auto outcome = ulsp::update::self_update(r, log_);
    ASSERT_TRUE(outcome) << outcome.error().what();
    EXPECT_EQ(outcome.value().kind, UpdateOutcome::Kind::available);
    EXPECT_EQ(outcome.value().to.to_string(), "0.0.2");
    EXPECT_EQ(tarball_hits(), 0);
    EXPECT_EQ(slurp(target_), "OLD-BINARY");
}

TEST_F(UpdateFlow, ChecksumMismatchIsRefused) {
    publish(tarball("EVIL-BINARY"), signer_, tarball("NEW-BINARY"));
    const auto outcome = ulsp::update::self_update(request(), log_);
    ASSERT_FALSE(outcome);
    EXPECT_EQ(outcome.error().code(), ErrorCode::integrity);
    EXPECT_NE(std::string(outcome.error().what()).find("sha256"), std::string::npos);
    EXPECT_EQ(slurp(target_), "OLD-BINARY");
    EXPECT_FALSE(fs::exists(ulsp::update::previous_path(target_)));
}

TEST_F(UpdateFlow, SignatureMismatchIsRefusedBeforeTheTarballIsFetched) {
    publish(tarball("NEW-BINARY"), ulsp::test::TestSigner{99});
    const auto outcome = ulsp::update::self_update(request(), log_);
    ASSERT_FALSE(outcome);
    EXPECT_EQ(outcome.error().code(), ErrorCode::integrity);
    EXPECT_EQ(tarball_hits(), 0);
    EXPECT_EQ(slurp(target_), "OLD-BINARY");
}

TEST_F(UpdateFlow, GoodUpdateReplacesThenRollbackRestores) {
    const auto outcome = ulsp::update::self_update(request(), log_);
    ASSERT_TRUE(outcome) << outcome.error().what();
    EXPECT_EQ(outcome.value().kind, UpdateOutcome::Kind::updated);
    EXPECT_EQ(slurp(target_), "NEW-BINARY");
    EXPECT_EQ(slurp(ulsp::update::previous_path(target_)), "OLD-BINARY");
    EXPECT_NE(log_.str().find("signature ok (timestamp:1)"), std::string::npos);

    ASSERT_TRUE(ulsp::update::rollback_binary(target_));
    EXPECT_EQ(slurp(target_), "OLD-BINARY");
}

TEST_F(UpdateFlow, DryRunVerifiesAndReplacesNothing) {
    auto r = request();
    r.dry_run = true;
    const auto outcome = ulsp::update::self_update(r, log_);
    ASSERT_TRUE(outcome) << outcome.error().what();
    EXPECT_EQ(outcome.value().kind, UpdateOutcome::Kind::verified);
    EXPECT_EQ(tarball_hits(), 1);
    EXPECT_EQ(slurp(target_), "OLD-BINARY");
}

TEST_F(UpdateFlow, UpToDateDownloadsNothing) {
    auto r = request();
    r.current = *ulsp::update::parse_version("0.0.2");
    const auto outcome = ulsp::update::self_update(r, log_);
    ASSERT_TRUE(outcome);
    EXPECT_EQ(outcome.value().kind, UpdateOutcome::Kind::up_to_date);
    EXPECT_EQ(server_.hits("/dl/SHA256SUMS"), 0);
}

TEST_F(UpdateFlow, ATarballWithoutTheBinaryIsRefused) {
    publish(ulsp::test::gzip_stored(ulsp::test::tar_of({{"elsewhere/ulsp", "X"}})), signer_);
    const auto outcome = ulsp::update::self_update(request(), log_);
    ASSERT_FALSE(outcome);
    EXPECT_EQ(outcome.error().code(), ErrorCode::integrity);
    EXPECT_EQ(slurp(target_), "OLD-BINARY");
}

TEST_F(UpdateFlow, AReleaseMissingAnAssetIsRefused) {
    server_.set("/repos/o/r/releases?per_page=100",
                Route{200, R"([{"tag_name": "v0.0.3", "assets": []}])", {}, {}, {}});
    const auto outcome = ulsp::update::self_update(request(), log_);
    ASSERT_FALSE(outcome);
    EXPECT_NE(std::string(outcome.error().what()).find("has no asset"), std::string::npos);
}

} // namespace
