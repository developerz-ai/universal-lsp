// Running as a service (docs/engine/daemon.md): the unit files `ulsp service`
// writes and their install/uninstall round trip, the systemd protocol pieces
// spoken natively ($LISTEN_FDS, $NOTIFY_SOCKET), and the footprint reader.
#include "../core/temp_dir.hpp"
#include "engine/daemon/footprint.hpp"
#include "engine/daemon/service.hpp"
#include "engine/daemon/socket_activation.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>

namespace {

using namespace ulsp;
namespace fs = std::filesystem;

// sockaddr_un::sun_path is 108 bytes on Linux: never derive a socket path from
// TMPDIR or the test name. This one lives directly under /tmp and is removed
// on scope exit, whether the test passes or fails.
class NotifySocketDir {
public:
    NotifySocketDir() {
        std::string pattern = "/tmp/ulsp-notify-XXXXXX";
        char* dir = ::mkdtemp(pattern.data());
        if (dir == nullptr) {
            throw std::system_error(errno, std::generic_category(), "mkdtemp " + pattern);
        }
        path_ = fs::path(dir);
    }

    ~NotifySocketDir() {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }

    NotifySocketDir(const NotifySocketDir&) = delete;
    NotifySocketDir& operator=(const NotifySocketDir&) = delete;

    fs::path path() const { return path_; }

private:
    fs::path path_;
};

std::string slurp(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

/// Every entry under `root`: path, then "dir" or the file's bytes.
std::map<std::string, std::string> tree(const fs::path& root) {
    std::map<std::string, std::string> out;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        const std::string rel = fs::relative(entry.path(), root).generic_string();
        out[rel] = entry.is_directory() ? std::string("dir") : slurp(entry.path());
    }
    return out;
}

class ServiceTest : public testing::Test {
protected:
    daemon::ServiceTarget systemd() const {
        daemon::ServiceTarget t;
        t.manager = daemon::ServiceManager::systemd;
        t.keep_dir = dir_.path() / "config";
        t.unit_dir = t.keep_dir / "systemd" / "user";
        t.executable = "/opt/ulsp tools/bin/ulsp";
        t.socket = "/run/user/1000/ulsp/1000.sock";
        return t;
    }

    test::TempDir dir_;
};

TEST_F(ServiceTest, PlaceholdersAreFilledAndAMissingOneIsAnError) {
    EXPECT_EQ(
        daemon::fill_placeholders("a=@ULSP_X@ b=@ULSP_Y@ @ULSP_X@ c@d", {{"X", "1"}, {"Y", "two"}}),
        "a=1 b=two 1 c@d");
    EXPECT_THROW((void)daemon::fill_placeholders("@ULSP_NOPE@", {}), core::InvariantError);
}

TEST_F(ServiceTest, SystemdUnitsAreThePackagingFilesFilledInForThisBinary) {
    const auto files = daemon::service_files(systemd());
    ASSERT_EQ(files.size(), 2U);
    EXPECT_EQ(files[0].path, systemd().unit_dir / "ulsp.socket");
    EXPECT_EQ(files[0].contents, slurp(fs::path(ULSP_SOURCE_DIR) / "packaging/systemd/ulsp.socket"))
        << "the socket unit has nothing to fill in";
    EXPECT_EQ(files[1].path, systemd().unit_dir / "ulsp.service");
    const std::string& unit = files[1].contents;
    EXPECT_EQ(unit.find("@ULSP_"), std::string::npos);
    EXPECT_NE(unit.find("ExecStart=\"/opt/ulsp tools/bin/ulsp\" daemon run\n"), std::string::npos);
    EXPECT_NE(unit.find("MemoryHigh=4G\n"), std::string::npos);
    EXPECT_NE(unit.find("MemoryMax=6G\n"), std::string::npos);
    EXPECT_NE(unit.find("Environment=ULSP_MEMORY_BUDGET=2G\n"), std::string::npos);
    EXPECT_NE(unit.find("RestrictAddressFamilies=AF_UNIX\n"), std::string::npos)
        << "no network, proven by the sandbox";
    EXPECT_NE(files[0].contents.find("ListenStream=%t/ulsp/%U.sock\n"), std::string::npos)
        << "the shim's path: $XDG_RUNTIME_DIR/ulsp/<uid>.sock";
}

TEST_F(ServiceTest, AnExecutablePathSystemdCannotQuoteIsAConfigError) {
    auto t = systemd();
    t.executable = "/opt/50%/ulsp";
    EXPECT_NE(daemon::service_files(t)[1].contents.find("ExecStart=\"/opt/50%%/ulsp\""),
              std::string::npos);
    t.executable = "/opt/a\"b/ulsp";
    EXPECT_THROW((void)daemon::service_files(t), core::ConfigError);
}

TEST_F(ServiceTest, LaunchdPlistCarriesTheLiteralSocketPathEscaped) {
    daemon::ServiceTarget t = systemd();
    t.manager = daemon::ServiceManager::launchd;
    t.unit_dir = dir_.path() / "Library" / "LaunchAgents";
    t.keep_dir = dir_.path() / "Library";
    t.executable = "/Apps/R&D/ulsp";
    t.socket = "/var/folders/x/T/ulsp-501/501.sock";
    t.memory_high = std::uint64_t{3} << 29; // 1.5 GiB
    const auto files = daemon::service_files(t);
    ASSERT_EQ(files.size(), 1U);
    EXPECT_EQ(files[0].path, t.unit_dir / "ai.developerz.ulsp.plist");
    EXPECT_NE(files[0].contents.find("<string>/Apps/R&amp;D/ulsp</string>"), std::string::npos);
    EXPECT_NE(files[0].contents.find("<string>/var/folders/x/T/ulsp-501/501.sock</string>"),
              std::string::npos);
    EXPECT_NE(files[0].contents.find("<string>768M</string>"), std::string::npos);
}

TEST_F(ServiceTest, InstallThenUninstallLeavesTheDirectoryByteIdentical) {
    const auto t = systemd();
    test::write_file(t.keep_dir / "other.conf", "keep me\n");
    for (const bool unit_dir_existed : {false, true}) {
        if (unit_dir_existed) {
            test::write_file(t.unit_dir / "someone-else.service", "[Service]\n");
        }
        const auto before = tree(dir_.path());
        std::ostringstream out;
        ASSERT_EQ(daemon::install_service(t, false, out), 0) << out.str();
        for (const auto& file : daemon::service_files(t)) {
            EXPECT_EQ(slurp(file.path), file.contents);
        }
        EXPECT_NE(out.str().find("systemctl --user enable --now ulsp.socket"), std::string::npos)
            << out.str();
        ASSERT_EQ(daemon::install_service(t, false, out), 0) << "idempotent";
        ASSERT_EQ(daemon::uninstall_service(t, false, out), 0) << out.str();
        EXPECT_EQ(tree(dir_.path()), before) << out.str();
    }
}

TEST_F(ServiceTest, DryRunWritesNothingAndSaysWhatItWould) {
    const auto t = systemd();
    const auto before = tree(dir_.path());
    std::ostringstream out;
    EXPECT_EQ(daemon::install_service(t, true, out), 0);
    EXPECT_EQ(tree(dir_.path()), before);
    EXPECT_NE(out.str().find((t.unit_dir / "ulsp.service").string()), std::string::npos);
    EXPECT_NE(out.str().find("ExecStart="), std::string::npos) << "prints the contents";
}

TEST_F(ServiceTest, UninstallRefusesWhileTheSocketIsEnabled) {
    const auto t = systemd();
    std::ostringstream out;
    ASSERT_EQ(daemon::install_service(t, false, out), 0);
    test::write_file(t.unit_dir / "sockets.target.wants" / "ulsp.socket", "");
    EXPECT_EQ(daemon::uninstall_service(t, false, out), 1);
    EXPECT_NE(out.str().find("systemctl --user disable --now ulsp.socket"), std::string::npos);
    EXPECT_TRUE(fs::exists(t.unit_dir / "ulsp.service")) << "nothing removed";
}

TEST_F(ServiceTest, StatusSaysWhatIsInstalledAndWhetherAnythingListens) {
    const auto t = systemd();
    std::ostringstream before;
    EXPECT_EQ(daemon::service_status(t, before), 1);
    EXPECT_NE(before.str().find("not installed"), std::string::npos) << before.str();
    std::ostringstream out;
    ASSERT_EQ(daemon::install_service(t, false, out), 0);
    std::ostringstream after;
    EXPECT_EQ(daemon::service_status(t, after), 0);
    EXPECT_NE(after.str().find("installed"), std::string::npos) << after.str();
    EXPECT_NE(after.str().find("nothing at"), std::string::npos) << after.str();
}

TEST(EngineDaemonActivation, ListenFdsAreOursOnlyForOurPidAndExactlyOne) {
    EXPECT_EQ(daemon::parse_listen_fds(nullptr, nullptr, 42), std::nullopt);
    EXPECT_EQ(daemon::parse_listen_fds("42", nullptr, 42), std::nullopt);
    EXPECT_EQ(daemon::parse_listen_fds("41", "1", 42), std::nullopt) << "our parent's";
    EXPECT_EQ(daemon::parse_listen_fds("42", "1", 42), daemon::listen_fds_start);
    EXPECT_THROW((void)daemon::parse_listen_fds("42", "2", 42), core::ConfigError);
    EXPECT_THROW((void)daemon::parse_listen_fds("42", "0", 42), core::ConfigError);
    EXPECT_THROW((void)daemon::parse_listen_fds("42", "1x", 42), core::ConfigError);
    EXPECT_THROW((void)daemon::parse_listen_fds("4x2", "1", 42), core::ConfigError);
}

TEST(EngineDaemonActivation, NotifySocketIsAnAbsolutePathOrAnAbstractName) {
    EXPECT_EQ(daemon::notify_address(nullptr), std::nullopt);
    EXPECT_EQ(daemon::notify_address(""), std::nullopt);
    EXPECT_EQ(daemon::notify_address("/run/user/1000/systemd/notify"),
              "/run/user/1000/systemd/notify");
    EXPECT_EQ(daemon::notify_address("@abc"), std::string("\0abc", 4));
    EXPECT_THROW((void)daemon::notify_address("relative/notify"), core::ConfigError);
    EXPECT_THROW((void)daemon::notify_address(("/" + std::string(200, 'x')).c_str()),
                 core::ConfigError);
}

TEST(EngineDaemonActivation, ReadinessIsOneDatagramToTheNotifySocket) {
    const NotifySocketDir temp_root;
    const fs::path long_tmp = temp_root.path() / std::string(sizeof(sockaddr_un{}.sun_path), 'x');
    ASSERT_TRUE(fs::create_directory(long_tmp));
    ASSERT_GT(long_tmp.string().size(), sizeof(sockaddr_un{}.sun_path));

    struct RestoreTmpdir {
        std::optional<std::string> original;

        ~RestoreTmpdir() {
            if (original) {
                ::setenv("TMPDIR", original->c_str(), 1);
            } else {
                ::unsetenv("TMPDIR");
            }
        }
    };

    const char* original = ::getenv("TMPDIR");
    const RestoreTmpdir restore{original ? std::optional<std::string>(original) : std::nullopt};
    ASSERT_EQ(::setenv("TMPDIR", long_tmp.c_str(), 1), 0);
    const NotifySocketDir dir;
    const fs::path path = dir.path() / "notify";
    ASSERT_LT(path.string().size(), sizeof(sockaddr_un{}.sun_path));
    const int receiver = ::socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    path.string().copy(static_cast<char*>(address.sun_path), sizeof(address.sun_path) - 1);
    ASSERT_EQ(::bind(receiver, reinterpret_cast<sockaddr*>(&address), sizeof(address)), 0);

    ASSERT_EQ(::setenv("NOTIFY_SOCKET", path.c_str(), 1), 0);
    EXPECT_TRUE(daemon::notify_service("READY=1"));
    std::array<char, 64> got{};
    const ssize_t n = ::recv(receiver, got.data(), got.size(), MSG_DONTWAIT);
    EXPECT_EQ(std::string(got.data(), n > 0 ? static_cast<std::size_t>(n) : 0), "READY=1");
    EXPECT_EQ(::recv(receiver, got.data(), got.size(), MSG_DONTWAIT), -1) << "exactly one";
    EXPECT_EQ(errno, EAGAIN);

    ASSERT_EQ(::unsetenv("NOTIFY_SOCKET"), 0);
    EXPECT_TRUE(daemon::notify_service("READY=1")) << "no manager: nothing to tell";
    ::close(receiver);
}

TEST(EngineDaemonFootprint, ProcStatusFieldsAreReadInBytes) {
    const auto f = daemon::parse_proc_status("Name:\tulsp\n"
                                             "Threads:\t3\n"
                                             "RssAnon:\t    4096 kB\n"
                                             "RssFile:\t    2048 kB\n"
                                             "RssShmem:\t       4 kB\n"
                                             "voluntary_ctxt_switches:\t10\n"
                                             "nonvoluntary_ctxt_switches:\t2\n");
    EXPECT_EQ(f.threads, 3U);
    EXPECT_EQ(f.anon_rss, 4096U * 1024);
    EXPECT_EQ(f.mapped_rss, 2052U * 1024);
    EXPECT_EQ(f.context_switches, 12U);
    EXPECT_EQ(daemon::parse_proc_status("").threads, 0U);
    EXPECT_THROW((void)daemon::parse_proc_status("Threads:\tmany\n"), core::ConfigError);
}

#if defined(__linux__)
TEST(EngineDaemonFootprint, ThisProcessIsReadAndAGoneOneIsNot) {
    const auto self = daemon::read_footprint("/proc/self");
    ASSERT_TRUE(self);
    EXPECT_GE(self->threads, 1U);
    EXPECT_GT(self->anon_rss, 0U);
    EXPECT_FALSE(daemon::read_footprint("/proc/not-a-pid"));
    daemon::release_memory(); // callable in any build: mimalloc or not
}
#endif

} // namespace
