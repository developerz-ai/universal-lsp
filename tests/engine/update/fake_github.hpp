// GitHub as `ulsp update` sees it, on loopback: a repository `o/r` whose releases a test
// publishes, each with this platform's archive, its SHA256SUMS and their signature.
#ifndef ULSP_TESTS_ENGINE_UPDATE_FAKE_GITHUB_HPP
#define ULSP_TESTS_ENGINE_UPDATE_FAKE_GITHUB_HPP

#include "engine/update/state.hpp"
#include "fixture_server.hpp"
#include "release_builder.hpp"

#include <chrono>
#include <functional>
#include <string>

namespace ulsp::test {

struct FakeRelease {
    std::string version;
    /// The bytes of its program.
    std::string binary;
    std::chrono::hours age{48};
    bool prerelease = false;
};

class FakeGithub {
public:
    /// Ages count back from `now`.
    explicit FakeGithub(update::WallTime now) : now_(now) { list(); }

    void publish(const FakeRelease& release, const TestSigner& by = TestSigner{}) {
        const std::string base = "/dl/" + release.version + "/";
        const std::string archive = archive_of(release.binary);
        const std::string sums = update::sha256_hex(archive) + "  " + archive_name() + "\n";
        serve(base + archive_name(), archive);
        serve(base + "SHA256SUMS", sums);
        serve(base + "SHA256SUMS.minisig",
              by.sign(sums, "ulsp v" + release.version + " SHA256SUMS"));
        std::string assets;
        for (const std::string& name :
             {archive_name(), std::string("SHA256SUMS"), std::string("SHA256SUMS.minisig")}) {
            assets += (assets.empty() ? "" : ",") + (R"({"name":")" + name) +
                      R"(","browser_download_url":")" + server.url(base + name) + R"("})";
        }
        releases_ += (releases_.empty() ? "" : ",") + (R"({"tag_name":"v)" + release.version) +
                     R"(","prerelease":)" + (release.prerelease ? "true" : "false") +
                     R"(,"published_at":")" + update::utc_text(now_ - release.age) +
                     R"(","assets":[)" + assets + "]}";
        list();
    }

    /// Where the archive of `version` is.
    static std::string archive_path(const std::string& version) {
        return "/dl/" + version + "/" + archive_name();
    }

    std::string api() const { return server.url("/repos/o/r"); }

    /// How often somebody asked what there is, every day's question and a person's.
    int asked() const { return server.hits(recent) + server.hits(all); }

    static constexpr const char* recent = "/repos/o/r/releases?per_page=20";
    static constexpr const char* all = "/repos/o/r/releases?per_page=100";

    /// Run before each answer about what is published next: who waits in it holds the release back.
    std::function<void()> meanwhile;

    FixtureServer server;

private:
    void serve(const std::string& path, const std::string& body) {
        Route route;
        route.body = body;
        route.meanwhile = meanwhile;
        server.set(path, std::move(route));
    }

    void list() {
        serve(recent, "[" + releases_ + "]");
        serve(all, "[" + releases_ + "]");
    }

    update::WallTime now_;
    std::string releases_;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_UPDATE_FAKE_GITHUB_HPP
