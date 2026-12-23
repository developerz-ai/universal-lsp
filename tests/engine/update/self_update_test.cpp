// The HTTP client and the whole self-update flow against a loopback fixture
// server: metadata → signature → checksum → archive → replace → rollback.
#include "../cli/command_output.hpp"
#include "../core/temp_dir.hpp"
#include "engine/update/command.hpp"
#include "engine/update/http.hpp"
#include "engine/update/install_location.hpp"
#include "engine/update/replace.hpp"
#include "engine/update/self_update.hpp"
#include "fixture_server.hpp"
#include "release_builder.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;
using ulsp::core::ErrorCode;
using ulsp::test::FixtureServer;
using ulsp::test::Route;
using ulsp::update::http_get;
using ulsp::update::HttpOptions;
using ulsp::update::Manager;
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
        target_ = dir_.path() / "ulsp";
        std::ofstream(target_, std::ios::binary) << "OLD-BINARY";
        publish(tarball("NEW-BINARY"), signer_);
    }

    std::string tarball_name() const {
        return "ulsp-" + std::string(ulsp::update::release_target()) + ".tar.gz";
    }

    std::string tarball(const std::string& binary) const {
        const std::string member = "ulsp-" + std::string(ulsp::update::release_target()) + "/" +
                                   std::string(ulsp::update::executable_name());
        return ulsp::test::gzip_stored(ulsp::test::tar_of({{member, binary}}));
    }

    /// Serves `archive`, SHA256SUMS over `sums_archive` (default: the same), signed by
    /// `by` as the sums of the release `signed_as`.
    void publish(const std::string& archive, const ulsp::test::TestSigner& by,
                 const std::string& sums_archive = {}, const std::string& signed_as = "v0.0.2") {
        const std::string sums =
            ulsp::update::sha256_hex(sums_archive.empty() ? archive : sums_archive) + "  " +
            tarball_name() + "\n";
        server_.set("/dl/" + tarball_name(), Route{200, archive, {}, {}, {}});
        server_.set("/dl/SHA256SUMS", Route{200, sums, {}, {}, {}});
        server_.set("/dl/SHA256SUMS.minisig",
                    Route{200, by.sign(sums, "ulsp " + signed_as + " SHA256SUMS"), {}, {}, {}});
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
    ulsp::test::TempDir dir_;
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

// The project's key signed every release: an old one, with a hole that was fixed
// since, must not pass for the newest.
TEST_F(UpdateFlow, AnotherReleasesSignatureIsRefusedBeforeTheTarballIsFetched) {
    publish(tarball("OLDER-BINARY"), signer_, {}, "v0.0.1");
    const auto outcome = ulsp::update::self_update(request(), log_);
    ASSERT_FALSE(outcome);
    EXPECT_EQ(outcome.error().code(), ErrorCode::integrity);
    EXPECT_NE(std::string(outcome.error().what()).find("ulsp v0.0.1 SHA256SUMS"),
              std::string::npos);
    EXPECT_EQ(tarball_hits(), 0);
    EXPECT_EQ(slurp(target_), "OLD-BINARY");
}

/// What the release's binary (release_stub.cpp) does while this lives.
class Stub {
public:
    explicit Stub(const char* act) { set(act); }

    ~Stub() { set(""); }

    Stub(const Stub&) = delete;
    Stub& operator=(const Stub&) = delete;
    Stub(Stub&&) = delete;
    Stub& operator=(Stub&&) = delete;

private:
    static void set(const char* act) {
#if defined(_WIN32)
        EXPECT_EQ(::_putenv_s("ULSP_STUB", act), 0);
#else
        EXPECT_EQ(::setenv("ULSP_STUB", act, 1), 0); // NOLINT(concurrency-mt-unsafe)
#endif
    }
};

TEST_F(UpdateFlow, GoodUpdateReplacesThenRollbackRestores) {
    const Stub stub("0.0.2");
    const std::string released = slurp(ULSP_RELEASE_STUB);
    publish(tarball(released), signer_);
    const auto outcome = ulsp::update::self_update(request(), log_);
    ASSERT_TRUE(outcome) << outcome.error().what();
    EXPECT_EQ(outcome.value().kind, UpdateOutcome::Kind::updated);
    EXPECT_TRUE(slurp(target_) == released) << "the target is not the released binary";
    EXPECT_EQ(slurp(ulsp::update::previous_path(target_)), "OLD-BINARY");
    EXPECT_NE(log_.str().find("signature ok (ulsp v0.0.2 SHA256SUMS)"), std::string::npos);

    ASSERT_TRUE(ulsp::update::rollback_binary(target_));
    EXPECT_EQ(slurp(target_), "OLD-BINARY");
}

// Signed, whole, and of no use here: a CPU or a system older than the release needs. The one
// that works must stay, as `--rollback` would run through the one that does not.
TEST_F(UpdateFlow, ABinaryThatDoesNotStartHereReplacesNothing) {
    publish(tarball(slurp(ULSP_RELEASE_STUB)), signer_);
    std::ofstream(ulsp::update::previous_path(target_), std::ios::binary) << "OLDER-BINARY";
    const auto refusal = [&](const char* act, std::chrono::milliseconds limit) {
        const Stub stub(act);
        auto r = request();
        r.start_limit = limit;
        const auto outcome = ulsp::update::self_update(r, log_);
        EXPECT_EQ(slurp(target_), "OLD-BINARY") << act;
        EXPECT_EQ(slurp(ulsp::update::previous_path(target_)), "OLDER-BINARY") << act;
        // The staged binary is gone, so the process that ran it is, too: Windows keeps it.
        EXPECT_EQ(std::distance(fs::directory_iterator(dir_.path()), fs::directory_iterator{}), 2)
            << act;
        return outcome ? std::string("updated") : outcome.error().problem();
    };
    const std::chrono::milliseconds enough = request().start_limit;
    const std::string killed = refusal("exit 132", enough);
    EXPECT_TRUE(killed.starts_with(
        "ulsp 0.0.2 does not run on this machine: `--version` ended with exit 132: "))
        << killed;
    EXPECT_TRUE(killed.ends_with(": Illegal instruction")) << killed; // its own last words
    EXPECT_EQ(refusal("0.0.1", enough),
              "ulsp 0.0.2 does not run on this machine: it says it is '0.0.1'");
    EXPECT_EQ(refusal("silent", enough),
              "ulsp 0.0.2 does not run on this machine: it says it is ''");
    EXPECT_EQ(refusal("hang", std::chrono::milliseconds{100}),
              "ulsp 0.0.2 does not run on this machine: it did not answer `--version` within "
              "100 ms");

    publish(tarball("no program at all"), signer_);
    EXPECT_NE(refusal("0.0.2", enough), "updated");
}

#if !defined(_WIN32)
// `ulsp update` typed at a terminal, or run by a program that keeps its end of a pipe open:
// a new binary that reads must find nothing there, and not wait for either.
TEST_F(UpdateFlow, TheNewBinaryIsAskedWithoutThisProcesssInput) {
    const Stub stub("ask");
    publish(tarball(slurp(ULSP_RELEASE_STUB)), signer_);
    std::array<int, 2> open_pipe{-1, -1};
    ASSERT_EQ(::pipe(open_pipe.data()), 0);
    const int input = ::dup(0);
    ASSERT_GE(::dup2(open_pipe[0], 0), 0);
    const auto outcome = ulsp::update::self_update(request(), log_);
    ::dup2(input, 0);
    for (const int fd : {open_pipe[0], open_pipe[1], input}) {
        ::close(fd);
    }
    ASSERT_TRUE(outcome) << outcome.error().what();
    EXPECT_EQ(outcome.value().kind, UpdateOutcome::Kind::updated);
}
#endif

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

TEST_F(UpdateFlow, ASystemPackageIsLeftAloneAndToldTheFileOfTheNewRelease) {
    const auto update = [&](Manager manager, const ulsp::update::UpdateRequest& with) {
        return ulsp::test::run_handler([&](ulsp::cli::Output& out) {
            return ulsp::update::update_binary({}, with, manager, out);
        });
    };
    try {
        update(Manager::system_package, request());
        ADD_FAILURE() << "replaced a file the package manager owns";
    } catch (const ulsp::cli::VerbFailure& e) {
        EXPECT_EQ(e.exit(), ulsp::cli::Exit::usage);
        EXPECT_NE(e.fix().find("/download/v0.0.2/ulsp_0.0.2_"), std::string::npos) << e.fix();
    }
    EXPECT_EQ(tarball_hits(), 0);
    EXPECT_EQ(slurp(target_), "OLD-BINARY");

    auto same = request();
    same.current = *ulsp::update::parse_version("0.0.2");
    EXPECT_EQ(update(Manager::system_package, same).summary, "ulsp 0.0.2 is up to date");

    // One with a repository needs no release looked up to be told its command.
    auto offline = request();
    offline.api = "http://127.0.0.1:1";
    EXPECT_THROW(update(Manager::npm, offline), ulsp::cli::VerbFailure);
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
