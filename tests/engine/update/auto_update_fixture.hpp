// An installed ulsp that updates itself, and the releases there are.
#ifndef ULSP_TESTS_ENGINE_UPDATE_AUTO_UPDATE_FIXTURE_HPP
#define ULSP_TESTS_ENGINE_UPDATE_AUTO_UPDATE_FIXTURE_HPP

#include "../cli/command_output.hpp"
#include "../core/temp_dir.hpp"
#include "engine/update/auto_update.hpp"
#include "engine/update/command.hpp"
#include "environment.hpp"
#include "fake_github.hpp"
#include "release_builder.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using ulsp::cli::Exit;
using ulsp::update::Installed;
using ulsp::update::parse_version;
using ulsp::update::UpdateState;
using ulsp::update::WallTime;

inline std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

inline void spit(const fs::path& path, std::string_view bytes) {
    std::ofstream(path, std::ios::binary | std::ios::trunc) << bytes;
}

/// An installed ulsp 1.0.1 and the releases there are.
class AutoUpdate : public ::testing::Test {
protected:
    AutoUpdate() {
        fs::create_directory(scratch_.path() / "bin");
        spit(binary(), "ulsp 1.0.1");
    }

    fs::path binary() const { return scratch_.path() / "bin" / "ulsp"; }

    /// The installed one as a program that starts, for the tests that go back to it.
    std::string starts_before() const {
        const std::string program = starting_program(released());
        spit(binary(), program);
        fs::permissions(binary(), fs::perms::owner_all);
        return program;
    }

    fs::path state_dir() const { return scratch_.path() / "state"; }

    Installed here(const std::string& version = "1.0.1") const {
        Installed here;
        here.request.api = github_.api();
        here.request.target = binary();
        here.request.current = *parse_version(version);
        here.request.key = TestSigner{}.key();
        here.request.release_target = std::string(ulsp::update::release_target());
        here.release_build = true;
        here.state = state_dir();
        return here;
    }

    /// `here`, where nobody answers for GitHub.
    Installed without_network() const {
        Installed offline = here();
        offline.request.api = "http://127.0.0.1:1";
        return offline;
    }

    /// Release `version`, whose program answers `--version` as ULSP_STUB says (release_stub.cpp).
    void publish(const std::string& version, std::chrono::hours age = 48h) {
        github_.publish({version, released(), age});
    }

    static std::string released() { return slurp(ULSP_RELEASE_STUB); }

    /// What `ulsp update --auto run` does `later` than the first look; its `outcome`.
    std::string run(const Installed& here, std::chrono::seconds later = 0s) {
        last_ = run_handler([&](ulsp::cli::Output& out) {
            return ulsp::update::run_automatic(here, now_ + later, out,
                                               [this](ulsp::core::LogLevel, std::string_view line) {
                                                   const std::scoped_lock lock(mutex_);
                                                   log_.emplace_back(line);
                                               });
        });
        return outcome(last_);
    }

    static std::string outcome(const Ran& ran) {
        const auto doc = ulsp::rpc::JsonDoc::parse(ran.data);
        return std::string(doc.root().require("outcome").as_string());
    }

    /// `ulsp update <flags>`, typed by a person at the ulsp `here`.
    Ran type(std::vector<std::string_view> flags, const Installed& here) const {
        flags.insert(flags.begin(), "update");
        return run_handler([&](ulsp::cli::Output& out) {
            return ulsp::update::run_update(parse_line(flags), out, {}, here);
        });
    }

    UpdateState state() const {
        const auto state = ulsp::update::load_state(state_dir());
        EXPECT_TRUE(state) << state.error().what();
        return state ? state.value() : UpdateState{};
    }

    bool due(const Installed& here, std::chrono::seconds later = 0s) const {
        return ulsp::update::automatic_update_due(here, now_ + later);
    }

    /// Only the program and what it replaced, if anything, are there.
    void expect_no_leftovers(int files) const {
        EXPECT_EQ(std::distance(fs::directory_iterator(binary().parent_path()), {}), files);
    }

    void expect_untouched() const {
        EXPECT_EQ(slurp(binary()), "ulsp 1.0.1");
        expect_no_leftovers(1);
    }

    // A test says itself what the environment forbids, wherever it runs.
    const Variable ci_{"CI", ""};
    const Variable no_track_{"DO_NOT_TRACK", ""};
    const Variable no_check_{"ULSP_NO_UPDATE_CHECK", ""};
    const Variable stub_{"ULSP_STUB", "1.0.2"};
    const WallTime now_ = *ulsp::update::parse_utc("2026-12-25T06:30:00Z");
    TempDir scratch_;
    FakeGithub github_{now_};
    std::mutex mutex_;
    std::vector<std::string> log_;
    Ran last_;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_UPDATE_AUTO_UPDATE_FIXTURE_HPP
