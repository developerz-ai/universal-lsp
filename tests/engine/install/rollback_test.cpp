// `ulsp update --rollback`, the built binary end to end, over an `ulsp install`
// update killed half way: the binary rolled back to may predate the journal, so
// the command settles it first. Removing that step (cli/main.cpp's hook, or its
// call in engine/src/update/command.cpp) fails this test.
#include "installer_fixture.hpp"
#include "previous_record.hpp"

#if !defined(_WIN32)
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <fstream>
#include <string>
#include <vector>

namespace {

using namespace ulsp::test::install_fixture;
using ulsp::install::InstallObserver;
using ulsp::install::InstallStep;

class RollbackTest : public InstallFixture {
protected:
    void SetUp() override {
        InstallFixture::SetUp();
        // Where the binary finds them: $XDG_STATE_HOME/ulsp/install.
        records_ = root_.path() / "state" / "ulsp" / "install";
    }

    /// What an older ulsp wrote: another command.
    ulsp::install::ClientPlan old_plan() const {
        const LaunchCommand runner{"/old/bin/ulsp", {"serve", "--mcp", "--no-daemon"}};
        return plan_client("claude", env_, runner).value();
    }

#if !defined(_WIN32)
    /// Runs `bin/ulsp args...` with only this test's home and state; its exit code.
    int ulsp(const fs::path& binary, std::vector<std::string> args) const {
        std::vector<std::string> env{"HOME=" + env_.home.string(),
                                     "XDG_STATE_HOME=" + (root_.path() / "state").string(),
                                     "XDG_CACHE_HOME=" + (root_.path() / "cache").string(),
                                     "PATH=/usr/bin:/bin", "ULSP_NO_UPDATE_CHECK=1"};
        args.insert(args.begin(), binary.string());
        std::vector<char*> argv;
        std::vector<char*> envp;
        argv.reserve(args.size() + 1);
        envp.reserve(env.size() + 1);
        for (auto& arg : args) {
            argv.push_back(arg.data());
        }
        for (auto& var : env) {
            envp.push_back(var.data());
        }
        argv.push_back(nullptr);
        envp.push_back(nullptr);
        pid_t child = 0;
        if (::posix_spawn(&child, argv[0], nullptr, nullptr, argv.data(), envp.data()) != 0) {
            ADD_FAILURE() << "cannot run " << binary;
            return -1;
        }
        int status = 0;
        EXPECT_EQ(::waitpid(child, &status, 0), child);
        return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }
#endif
};

INSTANTIATE_TEST_SUITE_P(Umask, RollbackTest, ulsp::test::umasks());

#if !defined(_WIN32)
TEST_P(RollbackTest, ARollbackSettlesAnUpdateKilledAfterItsJournal) {
    spit(env_.home / ".claude.json", "{\n  \"starts\": 1\n}\n");
    const auto before = snapshot(env_.home);
    ASSERT_TRUE(ulsp::install::install_client(old_plan(), records_, false));

    // The update, killed once the first config's journal names the new edit.
    const pid_t killed = ::fork();
    if (killed == 0) {
        const auto plan = ulsp::install::plan_install("claude", env_, launch_, false);
        const InstallObserver at = [](InstallStep step, const fs::path&) {
            if (step == InstallStep::journaled) {
                ::_exit(0);
            }
        };
        (void)ulsp::install::install_client(plan.value(), records_, false, at);
        ::_exit(1);
    }
    int status = 0;
    ASSERT_EQ(::waitpid(killed, &status, 0), killed);
    ASSERT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << "never journaled";
    const fs::path record = records_ / "claude" / "record.json";
    ASSERT_NE(slurp(record).find("\"previous\""), std::string::npos) << slurp(record);
    ASSERT_NE(previous_format_problem(slurp(record)), "") << "the reader must refuse a journal";

    // An installed binary with the one an update replaced beside it, told apart
    // by bytes appended to the older one (an executable runs with them).
    const fs::path bin = root_.path() / "bin";
    fs::create_directories(bin);
    fs::copy_file(ULSP_BINARY, bin / "ulsp");
    fs::copy_file(ULSP_BINARY, bin / ".ulsp.previous");
    std::ofstream(bin / ".ulsp.previous", std::ios::binary | std::ios::app)
        << "\nthe previous build\n";
    const std::string current = slurp(bin / "ulsp");
    const std::string previous = slurp(bin / ".ulsp.previous");
    ASSERT_NE(current, previous);
    ASSERT_EQ(ulsp(bin / "ulsp", {"update", "--rollback"}), 0);
    EXPECT_TRUE(slurp(bin / "ulsp") == previous) << "the previous build is not the active one";
    EXPECT_TRUE(slurp(bin / ".ulsp.previous") == current) << "the replaced build is not kept";

    const std::string settled = slurp(record);
    EXPECT_EQ(previous_format_problem(settled), "") << settled;
    EXPECT_EQ(settled.find("\"applied\":false"), std::string::npos) << settled;
    // The rolled-back build, now in place, reads it and gives the user's file back.
    ASSERT_EQ(ulsp(bin / "ulsp", {"uninstall", "--client", "claude"}), 0);
    EXPECT_EQ(snapshot(env_.home), before);
}
#endif

} // namespace
