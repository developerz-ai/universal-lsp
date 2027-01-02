// What an edit that was killed leaves beside a config: the next command puts the config
// back, or says where its contents are, and `ulsp doctor` names it meanwhile.
#include "engine/install/command.hpp"
#include "engine/install/project_entry.hpp"
#include "install/config_publication.hpp"
#include "installer_fixture.hpp"

#include <algorithm>
#include <optional>

namespace {

using namespace ulsp::test::install_fixture;
using ProjectState = ulsp::cli::ProjectEntry::State;
using ClientState = ulsp::cli::ClientSetup::State;

const std::string kOthers = "{\n  \"mcpServers\": {\n    \"docs\": {}\n  }\n}\n";

class ConfigLeftoverTest : public InstallFixture {
protected:
    fs::path repo() const {
        const fs::path at = root_.path() / "repo";
        fs::create_directories(at);
        return at;
    }

    fs::path shared() const { return repo() / ".mcp.json"; }

    fs::path recoveries() const { return records_.parent_path() / "recoveries"; }

    std::string install_project(bool dry_run = false) const {
        const auto done = ulsp::install::install_project(repo(), recoveries(), dry_run);
        EXPECT_TRUE(done) << (done ? "" : done.error().what());
        return done ? done.value() : "";
    }

    ulsp::cli::ClientSetup claude() const {
        const auto all = ulsp::install::client_setups(env_, launch_, records_);
        return *std::ranges::find(all, "claude", &ulsp::cli::ClientSetup::client);
    }

    /// The names in `dir` that an edit made for itself.
    static std::vector<std::string> litter(const fs::path& dir) {
        std::vector<std::string> out;
        for (const auto& entry : fs::directory_iterator(dir)) {
            if (const auto name = entry.path().filename().string();
                name.starts_with(".ulsp-edit-") || name.starts_with(".ulsp-tmp-")) {
                out.push_back(name);
            }
        }
        return out;
    }
};

INSTANTIATE_TEST_SUITE_P(Umask, ConfigLeftoverTest, ulsp::test::umasks());

TEST_P(ConfigLeftoverTest, AProjectsConfigThatIsGoneIsPutBackFirst) {
    spit(shared(), kOthers);
    const auto previous = killed_by_1_2(shared(), "0123");

    const auto found = ulsp::install::project_entry(repo());
    EXPECT_EQ(found.state, ProjectState::interrupted);
    EXPECT_EQ(found.leftover, previous);
    const auto planned = install_project(true);
    EXPECT_NE(planned.find(previous.string()), std::string::npos) << planned;
    EXPECT_FALSE(fs::exists(shared())) << "a dry run writes nothing";

    const auto report = install_project();
    EXPECT_NE(report.find("recovered " + shared().string()), std::string::npos) << report;
    const auto text = slurp(shared());
    EXPECT_NE(text.find("\"docs\""), std::string::npos) << text;
    EXPECT_NE(text.find("\"ulsp\""), std::string::npos) << text;
    EXPECT_EQ(litter(repo()), std::vector<std::string>{});
    EXPECT_EQ(ulsp::install::project_entry(repo()).state, ProjectState::shared);
}

TEST_P(ConfigLeftoverTest, AnotherConfigTakenMeanwhileStaysAndTheOldOneIsNamed) {
    spit(shared(), kOthers);
    const auto previous = killed_by_1_2(shared(), "0123");
    spit(shared(), "{}\n");
    const auto found = ulsp::install::project_entry(repo());
    EXPECT_EQ(found.state, ProjectState::absent);
    EXPECT_EQ(found.leftover, previous);

    const auto report = install_project();
    const auto kept = report.find("kept a previous configuration");
    ASSERT_NE(kept, std::string::npos) << report;
    const auto at = report.find(fs::canonical(recoveries()).string(), kept);
    ASSERT_NE(at, std::string::npos) << report;
    EXPECT_EQ(slurp(report.substr(at, report.find('\n', at) - at)), kOthers);
    EXPECT_EQ(slurp(shared()).find("docs"), std::string::npos);
    EXPECT_EQ(litter(repo()), std::vector<std::string>{});
}

// Killed after its work, before it had put away what the config held.
TEST_P(ConfigLeftoverTest, WhatAFinishedEditLeftIsNamedAndTakenAwayButNeverPutBack) {
    spit(shared(), kOthers);
    const auto previous = killed_by_1_2(shared(), "0123");
    fs::rename(previous.parent_path() / "destination", previous.parent_path() / "finished");
    const auto found = ulsp::install::project_entry(repo());
    EXPECT_EQ(found.state, ProjectState::no_file);
    EXPECT_EQ(found.leftover, previous);

    const auto report = install_project();
    EXPECT_EQ(report.find("recovered"), std::string::npos) << report;
    EXPECT_NE(report.find("kept a previous configuration"), std::string::npos) << report;
    EXPECT_EQ(slurp(shared()).find("docs"), std::string::npos);
    EXPECT_EQ(litter(repo()), std::vector<std::string>{});
}

// An edit takes its directory away in the order in which the disk lists it. Killed on the way it
// may leave the file that names it and not the lease, which half of all ext4 disks list before
// that. Every later command took this for an edit that still runs.
TEST_P(ConfigLeftoverTest, WhatWasBeingClearedAwayKeepsNobodyOut) {
    for (const std::string mark : {"destination", "finished"}) {
        for (const bool is_there : {true, false}) {
            SCOPED_TRACE(mark + (is_there ? ", with a config" : ", without one"));
            spit(shared(), kOthers);
            const auto previous = killed_by_1_2(shared(), "0123");
            const auto dir = previous.parent_path();
            fs::rename(dir / "destination", dir / mark);
            fs::rename(previous, is_there ? shared() : root_.path() / "deleted");
            fs::remove(dir / "lease");

            install_project();
            const auto text = slurp(shared());
            EXPECT_NE(text.find("\"ulsp\""), std::string::npos) << text;
            EXPECT_EQ(text.find("\"docs\"") != std::string::npos, is_there) << text;
            EXPECT_EQ(litter(repo()), std::vector<std::string>{});
        }
    }
}

// A repository can hold such a directory too, written by whoever made the repository.
TEST_P(ConfigLeftoverTest, AStageThatNoEditMadeIsNotTouched) {
    for (const fs::path& dir : {root_.path(), repo()}) {
        fs::permissions(dir, fs::perms::owner_all);
    }
    for (const std::string name : {"..", ".", "src", ".ulsp-tmp-/..", ".git"}) {
        spit(shared(), kOthers);
        const auto beside = root_.path() / "beside" / "a.txt";
        const auto inside = repo() / "src" / "b.txt";
        for (const auto& file : {beside, inside}) {
            fs::create_directories(file.parent_path());
            fs::permissions(file.parent_path(), fs::perms::owner_all);
            spit(file, "mine");
        }
        const auto staging = killed_by_1_2(shared(), "0123").parent_path();
        spit(shared(), kOthers);
        spit(staging / "stage", name + "\n1:2");

        static_cast<void>(ulsp::install::install_project(repo(), recoveries(), false));
        ASSERT_TRUE(fs::exists(beside)) << name;
        ASSERT_TRUE(fs::exists(inside)) << name;
        EXPECT_EQ(slurp(beside) + slurp(inside), "minemine") << name;
    }
}

// The records may be on another filesystem than the repository: the old config stays
// beside the new one, and is named once.
TEST_P(ConfigLeftoverTest, WhatCannotBePutAwayIsNamedOnce) {
    spit(recoveries(), "in the way");
    spit(shared(), kOthers);
    const auto previous = killed_by_1_2(shared(), "0123");
    spit(shared(), kOthers);
    const auto report = install_project();
    EXPECT_NE(report.find(previous.string()), std::string::npos) << report;
    EXPECT_NE(report.find("kept the previous"), std::string::npos) << report;
    EXPECT_EQ(slurp(previous), kOthers);
    EXPECT_EQ(ulsp::install::project_entry(repo()).leftover, fs::path());
    EXPECT_EQ(install_project().find("kept"), std::string::npos);
}

TEST_P(ConfigLeftoverTest, AProjectEditStillRunningIsNotTakenApart) {
    spit(shared(), kOthers);
    ulsp::install::ConfigPublication running(shared(), std::nullopt, {}, "0123");
    ASSERT_TRUE(running.capture(kOthers));
    ASSERT_FALSE(ulsp::install::install_project(repo(), recoveries(), false));
    EXPECT_FALSE(fs::exists(shared()));
    EXPECT_EQ(slurp(running.backup()), kOthers);
    ASSERT_TRUE(running.finish());
}

TEST_P(ConfigLeftoverTest, AClientsConfigThatIsGoneFailsDoctorAndTheNextInstallPutsItBack) {
    const auto file = env_.home / ".claude.json";
    spit(file, "{\n  \"starts\": 1\n}\n");
    install("claude");
    ASSERT_EQ(claude().state, ClientState::current);
    const auto record = slurp(records_ / "claude" / "record.json");
    const auto at = record.find("\"operation\":\"") + 13;
    const auto previous = killed_by_1_2(file, record.substr(at, record.find('"', at) - at));

    const auto setup = claude();
    EXPECT_EQ(setup.state, ClientState::interrupted);
    EXPECT_EQ(setup.leftover, previous);
    const auto report = install("claude");
    EXPECT_NE(report.find("recovered " + file.string()), std::string::npos) << report;
    EXPECT_NE(slurp(file).find("starts"), std::string::npos);
    EXPECT_EQ(claude().state, ClientState::current);
    EXPECT_EQ(litter(env_.home), std::vector<std::string>{});
}

// The record is gone with the state directory: the leftover alone says what happened.
TEST_P(ConfigLeftoverTest, AFirstInstallPutsBackWhatAnEarlierOneTook) {
    const auto file = env_.home / ".claude.json";
    spit(file, "{\n  \"starts\": 1\n}\n");
    killed_by_1_2(file, "0123");
    EXPECT_EQ(claude().state, ClientState::interrupted);
    const auto report = install("claude");
    EXPECT_NE(report.find("recovered " + file.string()), std::string::npos) << report;
    EXPECT_NE(slurp(file).find("starts"), std::string::npos);
    uninstall("claude");
    EXPECT_EQ(slurp(file), "{\n  \"starts\": 1\n}\n");
}

TEST_P(ConfigLeftoverTest, AFirstInstallClearsWhatDoctorNames) {
    const auto file = env_.home / ".claude.json";
    spit(file, "{}\n");
    const auto previous = killed_by_1_2(file, "0123");
    spit(file, "{}\n");
    ASSERT_EQ(claude().leftover, previous);
    install("claude");
    EXPECT_EQ(claude().leftover, fs::path());
    EXPECT_EQ(litter(env_.home), std::vector<std::string>{});
}

} // namespace
