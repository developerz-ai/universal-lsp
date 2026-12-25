#ifndef ULSP_TESTS_INSTALLER_FIXTURE_HPP
#define ULSP_TESTS_INSTALLER_FIXTURE_HPP

#include "../core/temp_dir.hpp"
#include "../core/umask.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/install/clients.hpp"
#include "engine/install/installer.hpp"
#include "engine/update/verify.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace ulsp::test::install_fixture {

namespace fs = std::filesystem;
using ulsp::install::Environment;
using ulsp::install::LaunchCommand;
using ulsp::install::plan_client;
using ulsp::install::Platform;

inline std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

inline void spit(const fs::path& path, std::string_view bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << bytes;
}

/// Every file (with its bytes) and directory under `root`.
inline std::map<std::string, std::string> snapshot(const fs::path& root) {
    std::map<std::string, std::string> tree;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        const std::string rel = fs::relative(entry.path(), root).generic_string();
        tree[rel] = entry.is_directory() ? "<dir>" : slurp(entry.path());
    }
    return tree;
}

/// What ulsp up to 1.2.0 left when it was killed between moving `file` away and
/// giving its name to the new contents. Returns where the config now is.
inline fs::path killed_by_1_2(const fs::path& file, const std::string& operation) {
    ulsp::core::PrivateDir staging(file.parent_path(), ".ulsp-edit-" + operation + "-");
    staging.keep_contents(true);
    const fs::path& dir = staging.path();
    spit(dir / "replacement", "{}\n");
    spit(dir / "staged", "");
    spit(dir / "lease", "");
    spit(dir / "destination", file.filename().string() + "\n" + operation);
    spit(dir / "expected.sha256", ulsp::update::sha256_hex(slurp(file)));
    fs::rename(file, dir / "previous");
    // As the config's own path is spelled: macOS reaches its temporary directory through a link.
    return file.parent_path() / dir.filename() / "previous";
}

/// Each file derives its own suite and instantiates it there: `bin/dev test`
/// reads the test names per file.
class InstallFixture : public ulsp::test::StagingUmaskTest {
protected:
    void SetUp() override {
        StagingUmaskTest::SetUp();
        prepare();
    }

    void prepare() {
        env_.platform = Platform::linux_like;
        env_.home = root_.path() / "home";
        env_.config = env_.home / ".config";
        env_.codex_home = env_.home / ".codex";
        env_.appdata = env_.home / "AppData";
        records_ = root_.path() / "state" / "install";
        fs::create_directories(env_.home);
#if !defined(_WIN32)
        fs::permissions(root_.path(), fs::perms::owner_all);
#endif
    }

    ulsp::install::ClientPlan plan(std::string_view client) const {
        return plan_client(client, env_, launch_).value();
    }

    std::string install(std::string_view client, bool dry_run = false) const {
        const auto done = ulsp::install::install_client(plan(client), records_, dry_run);
        EXPECT_TRUE(done) << (done ? "" : done.error().what());
        return done ? done.value() : "";
    }

    std::string uninstall(std::string_view client, bool dry_run = false) const {
        const auto done = ulsp::install::uninstall_client(plan(client), records_, dry_run);
        EXPECT_TRUE(done) << (done ? "" : done.error().what());
        return done ? done.value() : "";
    }

    ulsp::test::TempDir root_;
    Environment env_;
    fs::path records_;
    LaunchCommand launch_{"/opt/ulsp/bin/ulsp", {"serve", "--mcp"}};
};

} // namespace ulsp::test::install_fixture

#endif // ULSP_TESTS_INSTALLER_FIXTURE_HPP
