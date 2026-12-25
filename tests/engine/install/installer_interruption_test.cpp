// Install and uninstall killed between any two of their steps. A child process
// ends with _exit at the step, so no destructor tidies up after it.
#include "installer_fixture.hpp"

#if !defined(_WIN32)
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <vector>
#if defined(__linux__)
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/syscall.h>

#include <cerrno>
#include <cstddef>
#endif

namespace {

using namespace ulsp::test::install_fixture;
using ulsp::install::InstallObserver;
using ulsp::install::InstallStep;

constexpr int killed = 42;

#if defined(__linux__)
/// This process from now on is on a filesystem without RENAME_NOREPLACE (NFS, an
/// older kernel): a new name is published as a hard link.
bool without_rename_noreplace() {
    sock_filter code[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_renameat2, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EINVAL),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    const sock_fprog filter{std::size(code), code};
    return ::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 &&
           ::prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &filter) == 0;
}
#endif

/// Runs `command` in a child that ends at the first step `at` returns true for.
/// False when it ran to its end.
template <class Command, class At>
bool kill_at(const Command& command, const At& at) {
    const pid_t child = ::fork();
    if (child == 0) {
        const auto done = command([&](InstallStep step, const fs::path& file) {
            if (at(step, file)) {
                ::_exit(killed);
            }
        });
        ::_exit(done ? 0 : 1);
    }
    int status = 0;
    EXPECT_EQ(::waitpid(child, &status, 0), child);
    EXPECT_TRUE(WIFEXITED(status));
    EXPECT_TRUE(WEXITSTATUS(status) == 0 || WEXITSTATUS(status) == killed) << status;
    return WIFEXITED(status) && WEXITSTATUS(status) == killed;
}

class InstallInterruptionTest : public InstallFixture {
protected:
    ulsp::install::ClientPlan hooked() const {
        return plan_client("claude", env_, launch_, true).value();
    }

    auto installing() const {
        return [this](const InstallObserver& at) {
            return ulsp::install::install_client(hooked(), records_, false, at);
        };
    }

    auto uninstalling() const {
        return [this](const InstallObserver& at) {
            return ulsp::install::uninstall_client(hooked(), records_, false, at);
        };
    }

    void start(bool existing) const {
        fs::remove_all(env_.home);
        fs::remove_all(root_.path() / "state");
        fs::create_directories(env_.home);
        if (existing) {
            spit(config(), "{\n  \"starts\": 1\n}\n");
            spit(env_.home / ".claude" / "CLAUDE.md", "# Mine\n");
            spit(env_.home / ".claude" / "settings.json", "{\"model\":\"opus\"}\n");
        }
    }

    fs::path config() const { return env_.home / ".claude.json"; }
};

INSTANTIATE_TEST_SUITE_P(Umask, InstallInterruptionTest, ulsp::test::umasks());

TEST_P(InstallInterruptionTest, AnInstallKilledAtAnyStepIsUndone) {
    for (const bool existing : {true, false}) {
        for (int kill = 0;; ++kill) {
            start(existing);
            const auto before = snapshot(env_.home);
            int step = 0;
            const bool dead =
                kill_at(installing(), [&](InstallStep, const fs::path&) { return step++ == kill; });
            const auto undone = uninstalling()({});
            ASSERT_TRUE(undone) << kill << ": " << undone.error().what();
            EXPECT_EQ(snapshot(env_.home), before) << "step " << kill << ", existing " << existing;
            EXPECT_FALSE(fs::exists(records_ / "claude")) << kill;
            if (!dead) {
                // 3 configs, and 2 steps for the record. Only an existing config
                // is opened and captured.
                EXPECT_EQ(kill, existing ? 23 : 17) << "a step was not reported";
                break;
            }
        }
    }
}

// Killed at any moment, a config holds what it held before or what install writes: its
// name is never vacant.
TEST_P(InstallInterruptionTest, AConfigIsThereWithAllItHeldAtEveryStep) {
    start(true);
    int seen = 0;
    const InstallObserver at = [&](InstallStep step, const fs::path& file) {
        if (file.extension() == ".json" && file.filename() != "record.json") {
            ++seen;
            EXPECT_NE(slurp(file).find(file == config() ? "starts" : "model"), std::string::npos)
                << file << " at step " << static_cast<int>(step);
        }
    };
    ASSERT_TRUE(installing()(at));
    ASSERT_TRUE(uninstalling()(at));
    EXPECT_GE(seen, 24);
}

TEST_P(InstallInterruptionTest, AClientSavingAfterAKilledInstallKeepsItsChange) {
    for (int kill = 0;; ++kill) {
        start(true);
        int step = 0;
        const bool dead =
            kill_at(installing(), [&](InstallStep, const fs::path&) { return step++ == kill; });
        std::string text = slurp(config());
        const auto starts = text.find("\"starts\": 1");
        const bool saved = starts != std::string::npos; // else killed with it captured
        if (saved) {
            text.replace(starts, 11, "\"starts\": 2");
            spit(env_.home / "client.tmp", text);
            fs::rename(env_.home / "client.tmp", config());
        }
        const auto undone = uninstalling()({});
        ASSERT_TRUE(undone) << kill << ": " << undone.error().what();
        EXPECT_EQ(slurp(config()), saved ? "{\n  \"starts\": 2\n}\n" : "{\n  \"starts\": 1\n}\n")
            << "step " << kill << "\n"
            << undone.value();
        if (!dead) {
            break;
        }
    }
}

#if defined(__linux__)
TEST_P(InstallInterruptionTest, AnEditPublishedAsAHardLinkIsStillOursAfterTheClientSaves) {
    for (const bool existing : {true, false}) {
        start(existing);
        ASSERT_TRUE(kill_at(
            [&](const InstallObserver& at) {
                if (!without_rename_noreplace()) {
                    ::_exit(killed + 1);
                }
                return installing()(at);
            },
            [&](InstallStep step, const fs::path& file) {
                return step == InstallStep::published && file == config();
            }));
        const auto text = slurp(config());
        ASSERT_NE(text.find("ulsp"), std::string::npos);
        spit(env_.home / "client.tmp", text + "\n");
        fs::rename(env_.home / "client.tmp", config());
        const auto undone = uninstalling()({});
        ASSERT_TRUE(undone) << undone.error().what();
        EXPECT_EQ(slurp(config()).find("ulsp"), std::string::npos) << undone.value();
    }
}
#endif

TEST_P(InstallInterruptionTest, AnEditPublishedButNotConfirmedIsStillOurs) {
    start(true);
    ASSERT_TRUE(kill_at(installing(), [&](InstallStep step, const fs::path& file) {
        return step == InstallStep::published && file == config();
    }));
    std::string text = slurp(config());
    ASSERT_NE(text.find("ulsp"), std::string::npos);
    text.replace(text.find("\"starts\": 1"), 11, "\"starts\": 2");
    spit(env_.home / "client.tmp", text);
    fs::rename(env_.home / "client.tmp", config());
    const auto undone = uninstalling()({});
    ASSERT_TRUE(undone) << undone.error().what();
    EXPECT_EQ(slurp(config()), "{\n  \"starts\": 2\n}\n") << undone.value();
}

TEST_P(InstallInterruptionTest, AnIdenticalFileCreatedAfterAKilledInstallIsKept) {
    start(false);
    ASSERT_TRUE(uninstalling()({}));
    ASSERT_TRUE(installing()({}));
    const auto planned = slurp(config());
    start(false);
    ASSERT_TRUE(kill_at(installing(), [&](InstallStep step, const fs::path& file) {
        return step == InstallStep::journaled && file == config();
    }));
    spit(config(), planned);
    const auto undone = uninstalling()({});
    ASSERT_TRUE(undone) << undone.error().what();
    ASSERT_TRUE(fs::exists(config())) << undone.value();
    EXPECT_EQ(slurp(config()), planned);
    EXPECT_NE(undone.value().find("left " + config().string()), std::string::npos)
        << undone.value();
}

TEST_P(InstallInterruptionTest, AFifoInPlaceOfAConfigIsRefusedWithoutWaiting) {
    ASSERT_EQ(::mkfifo(config().c_str(), 0600), 0);
    const auto done = installing()({});
    ASSERT_FALSE(done);
    EXPECT_NE(std::string(done.error().what()).find("not a regular file"), std::string::npos)
        << done.error().what();
}

TEST_P(InstallInterruptionTest, AnUninstallKilledAtAnyStepFinishesOnRetry) {
    for (const bool existing : {true, false}) {
        for (int kill = 0;; ++kill) {
            start(existing);
            const auto before = snapshot(env_.home);
            ASSERT_TRUE(installing()({}));
            int step = 0;
            const bool dead = kill_at(uninstalling(),
                                      [&](InstallStep, const fs::path&) { return step++ == kill; });
            const auto undone = uninstalling()({});
            ASSERT_TRUE(undone) << kill << ": " << undone.error().what();
            EXPECT_EQ(snapshot(env_.home), before) << "step " << kill << ", existing " << existing;
            if (!dead) {
                break;
            }
        }
    }
}

} // namespace
#endif
