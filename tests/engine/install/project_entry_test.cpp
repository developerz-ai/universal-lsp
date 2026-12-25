// `ulsp install --project`: the entry a repository shares, what it starts on machines that
// have ulsp, Bun, Node or none of them, and the edits to a `.mcp.json` that is committed.
#include "engine/install/command.hpp"
#include "engine/install/project_entry.hpp"
#include "engine/rpc/json.hpp"
#include "installer_fixture.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <memory>

namespace {

namespace fs = std::filesystem;
using State = ulsp::cli::ProjectEntry::State;
using ulsp::install::install_project;
using ulsp::install::kSharedLaunch;
using ulsp::install::project_entry;
using ulsp::install::uninstall_project;
using ulsp::install::what_starts;
using ulsp::test::install_fixture::slurp;
using ulsp::test::install_fixture::spit;

/// As the docs show it, and as biome and prettier leave it: a line for each argument.
const std::string kAlone = "{\n"
                           "  \"mcpServers\": {\n"
                           "    \"ulsp\": {\n"
                           "      \"type\": \"stdio\",\n"
                           "      \"command\": \"sh\",\n"
                           "      \"args\": [\n"
                           "        \"-c\",\n"
                           "        \"" +
                           std::string(kSharedLaunch) +
                           "\"\n"
                           "      ]\n"
                           "    }\n"
                           "  }\n"
                           "}\n";

std::string with_ulsp(const std::string& entry) {
    return "{\n  \"mcpServers\": {\n    \"docs\": { \"command\": \"docs-mcp\" },\n    \"ulsp\": " +
           entry + ",\n    \"last\": {\n      \"command\": \"z\"\n    }\n  }\n}\n";
}

class ProjectEntryTest : public testing::Test {
protected:
    std::string install(bool dry_run = false) {
        const auto done = install_project(repo(), recoveries(), dry_run);
        EXPECT_TRUE(done) << (done ? "" : done.error().what());
        return done ? done.value() : "";
    }

    std::string uninstall(bool dry_run = false) {
        const auto done = uninstall_project(repo(), recoveries(), dry_run);
        EXPECT_TRUE(done) << (done ? "" : done.error().what());
        return done ? done.value() : "";
    }

    fs::path repo() {
        const fs::path at = root_.path() / "repo";
        fs::create_directories(at);
        return at;
    }

    fs::path recoveries() const { return root_.path() / "state" / "recoveries"; }

    fs::path file() { return repo() / ".mcp.json"; }

    State state() { return project_entry(repo()).state; }

    ulsp::test::TempDir root_;
};

TEST_F(ProjectEntryTest, WritesTheFileAndTakesItAwayAgain) {
    EXPECT_EQ(state(), State::no_file);
    const auto planned = install(true);
    EXPECT_NE(planned.find("+    \"ulsp\": {"), std::string::npos) << planned;
    EXPECT_FALSE(fs::exists(file())) << "a dry run writes nothing";
    const auto report = install();
    EXPECT_NE(report.find("wrote " + file().string()), std::string::npos) << report;
    EXPECT_NE(report.find("next: commit"), std::string::npos) << report;
    EXPECT_EQ(slurp(file()), kAlone);
    EXPECT_EQ(state(), State::shared);
    EXPECT_NE(install().find("already"), std::string::npos);
    EXPECT_EQ(slurp(file()), kAlone) << "a second time changes nothing";
    uninstall(true);
    EXPECT_EQ(slurp(file()), kAlone);
    uninstall();
    EXPECT_FALSE(fs::exists(file())) << "nothing else was in it";
    EXPECT_NE(uninstall().find("no ulsp entry"), std::string::npos);
}

TEST_F(ProjectEntryTest, KeepsEveryOtherByteOfAFileThatIsThere) {
    for (const std::string before :
         {"{\n    \"mcpServers\": {\n        \"docs\": { \"command\": \"docs-mcp\" }\n    }\n}",
          "{\r\n\t\"mcpServers\": {\r\n\t\t\"docs\": {}\r\n\t},\r\n\t\"x\": 1\r\n}\r\n",
          "{\"mcpServers\": {\"docs\": {\"command\": \"docs-mcp\"}}}"}) {
        spit(file(), before);
        EXPECT_EQ(state(), State::absent);
        install();
        const auto after = slurp(file());
        EXPECT_EQ(state(), State::shared) << after;
        EXPECT_EQ(after.find("\r\n") != std::string::npos,
                  before.find("\r\n") != std::string::npos);
        uninstall();
        EXPECT_EQ(slurp(file()), before);
    }
}

// What people have: the entry `ulsp install` wrote for one person, the docs' own npx line,
// and what this text was before.
TEST_F(ProjectEntryTest, AnOlderEntryIsReplacedWhereItStands) {
    const std::string earlier = "command -v ulsp >/dev/null && exec ulsp serve --mcp; ";
    for (
        const auto& [entry, was] : std::vector<std::pair<std::string, State>>{
            {R"({ "command": "ulsp", "args": ["serve", "--mcp"] })", State::needs_ulsp},
            {R"({ "type": "stdio", "command": "/opt/a b/bin/ulsp", "args": ["serve", "--mcp"] })",
             State::needs_ulsp},
            {R"({ "command": "C:\\Programs\\ulsp\\bin\\ulsp.exe", "args": ["serve", "--mcp"] })",
             State::needs_ulsp},
            {R"({ "command": "npx", "args": ["-y", "@developerz.ai/ulsp", "serve", "--mcp"] })",
             State::fetches},
            {R"({ "command": "npx", "args": ["@developerz.ai/ulsp@latest", "serve", "--mcp"] })",
             State::fetches},
            {R"({ "command": "bunx", "args": ["@developerz.ai/ulsp", "serve", "--mcp"] })",
             State::fetches},
            {R"({ "command": "sh", "args": ["-c", ")" + earlier +
                 R"(exec npx -y @developerz.ai/ulsp@latest serve --mcp"] })",
             State::reworded},
            {R"({ "command": "sh", "args": ["-c", ")" + earlier +
                 R"(exec $(command -v bunx || echo npx -y) @developerz.ai/ulsp@latest serve --mcp"] })",
             State::reworded}}) {
        EXPECT_EQ(what_starts(entry), was) << entry;
        spit(file(), with_ulsp(entry));
        EXPECT_EQ(state(), was) << entry;
        const auto report = install();
        EXPECT_NE(report.find("updated " + file().string()), std::string::npos) << report;
        const auto after = slurp(file());
        EXPECT_EQ(state(), State::shared) << after;
        EXPECT_LT(after.find("\"docs\""), after.find("\"ulsp\"")) << after;
        EXPECT_LT(after.find("\"ulsp\""), after.find("\"last\"")) << "in its place\n" << after;
        uninstall();
        EXPECT_EQ(slurp(file()).find("ulsp"), std::string::npos);
        EXPECT_NE(slurp(file()).find("\"last\""), std::string::npos);
    }
}

TEST_F(ProjectEntryTest, WhatElseAnOlderEntryHoldsStays) {
    spit(file(), with_ulsp("{\n      \"env\": {\n        \"ULSP_MEMORY_BUDGET\": \"1G\"\n      },\n"
                           "      \"command\": \"ulsp\",\n      \"args\": [\"serve\", \"--mcp\"]\n"
                           "    }"));
    install();
    const auto after = slurp(file());
    EXPECT_EQ(state(), State::shared) << after;
    const auto doc = ulsp::rpc::JsonDoc::parse(after);
    const auto entry = doc.root().require("mcpServers").require("ulsp");
    EXPECT_EQ(entry.require("env").require("ULSP_MEMORY_BUDGET").as_string(), "1G") << after;
    EXPECT_EQ(entry.require("command").as_string(), "sh");
    EXPECT_NE(install().find("already"), std::string::npos) << "and that is up to date";
}

TEST_F(ProjectEntryTest, AnEntryThatStartsSomethingElseIsLeftAlone) {
    for (const std::string entry :
         {R"({ "command": "docker", "args": ["run", "--rm", "-i", "ghcr.io/developerz-ai/ulsp"] })",
          R"({ "command": "npx", "args": ["-y", "@developerz.ai/ulsp@1.0.0", "serve", "--mcp"] })",
          R"({ "command": "ulsp", "args": ["serve", "--mcp", "--no-daemon"] })",
          R"({ "command": "sh", "args": ["-c", "exec my-ulsp serve --mcp"] })",
          R"({ "command": "npx", "args": ["-y", "someone-elses-ulsp", "serve", "--mcp"] })",
          R"({ "type": "http", "url": "https://ulsp.example" })", R"("ulsp")"}) {
        EXPECT_EQ(what_starts(entry), State::own) << entry;
        const auto before = with_ulsp(entry);
        spit(file(), before);
        const auto refused = install_project(repo(), recoveries(), false);
        ASSERT_FALSE(refused) << entry;
        EXPECT_NE(refused.error().problem().find("starts something else"), std::string::npos)
            << refused.error().what();
        EXPECT_NE(uninstall().find("left "), std::string::npos);
        EXPECT_EQ(slurp(file()), before);
    }
}

TEST_F(ProjectEntryTest, SaysTheCommandLineOfAnEntry) {
    using ulsp::install::command_line_of;
    EXPECT_EQ(command_line_of(R"({ "command": "/opt/my bin/ulsp", "args": ["serve", "--mcp"] })"),
              "'/opt/my bin/ulsp' serve --mcp");
    EXPECT_EQ(command_line_of(R"({ "type": "http", "url": "https://ulsp.example" })"), "");
    EXPECT_EQ(project_entry(repo()).starts, "");
    install();
    EXPECT_TRUE(project_entry(repo()).starts.starts_with("sh -c 'command -v ulsp"))
        << project_entry(repo()).starts;
}

TEST_F(ProjectEntryTest, ABrokenFileIsNamedAndNotTouched) {
    spit(file(), "{ \"mcpServers\": { \"docs\" } }\n");
    const auto found = project_entry(repo());
    EXPECT_EQ(found.state, State::unreadable);
    EXPECT_FALSE(found.problem.empty());
    EXPECT_FALSE(install_project(repo(), recoveries(), false));
    EXPECT_FALSE(uninstall_project(repo(), recoveries(), false));
    EXPECT_EQ(slurp(file()), "{ \"mcpServers\": { \"docs\" } }\n");
}

TEST(ProjectCommand, IsForTheRepositoryOrForAClient) {
    const auto refused = [](const std::vector<std::string_view>& args) {
        std::ostringstream progress;
        ulsp::rpc::MutDoc doc;
        ulsp::cli::Output out{progress, doc, doc.object()};
        try {
            static_cast<void>(ulsp::install::run_install(ulsp::cli::parse(args), out));
        } catch (const ulsp::cli::UsageError& e) {
            return e.problem() + " (" + e.fix() + ")";
        }
        return std::string("not refused");
    };
    EXPECT_TRUE(refused({"install"}).starts_with("`install` needs --client ("))
        << refused({"install"});
    EXPECT_NE(refused({"install"}).find("--project"), std::string::npos);
    EXPECT_TRUE(refused({"uninstall"}).starts_with("`uninstall` needs --client ("));
    EXPECT_TRUE(refused({"install", "--project", "--client", "zed"}).starts_with("--client and"));
    EXPECT_TRUE(refused({"install", "--project", "--hooks"}).starts_with("--hooks is for"));
    EXPECT_TRUE(
        refused({"install", "--client", "zed", "--root", "."}).starts_with("--root is for"));
    EXPECT_NE(refused({"install", "--project", "--root", "no/such"}).find("not a directory"),
              std::string::npos);
}

#if !defined(_WIN32)
/// Runs the entry as a client does, with nothing on PATH but the directories `path`, and
/// returns what was started, or the shell's own words. Every program there says its name.
std::string started(const std::string& path) {
    const std::string line = "PATH='" + path + "' /bin/sh -c '" + std::string(kSharedLaunch) +
                             "' 2>&1; echo \"exit $?\"";
    const std::unique_ptr<FILE, int (*)(FILE*)> pipe(::popen(line.c_str(), "r"), ::pclose);
    std::string out;
    std::array<char, 256> buffer{};
    while (pipe && std::fgets(buffer.data(), buffer.size(), pipe.get()) != nullptr) {
        out += buffer.data();
    }
    return out;
}

TEST_F(ProjectEntryTest, StartsWhatTheMachineHas) {
    ASSERT_EQ(kSharedLaunch.find('\''), std::string_view::npos);
    const auto machine = [&](const std::string& name, const std::vector<std::string>& programs) {
        const fs::path bin = root_.path() / name;
        for (const auto& program : programs) {
            spit(bin / program, "#!/bin/sh\necho \"" + program + " $# $*\"\n");
            fs::permissions(bin / program, fs::perms::owner_all);
        }
        return bin.string();
    };
    const std::string ulsp = "ulsp 2 serve --mcp\nexit 0\n";
    const std::string bunx = "bunx 3 @developerz.ai/ulsp@latest serve --mcp\nexit 0\n";
    const std::string npx = "npx 4 -y @developerz.ai/ulsp@latest serve --mcp\nexit 0\n";
    EXPECT_EQ(started(machine("all", {"ulsp", "bunx", "npx"})), ulsp);
    EXPECT_EQ(started(machine("bun-and-node", {"bunx", "npx"})), bunx);
    EXPECT_EQ(started(machine("bun", {"bunx"})), bunx);
    EXPECT_EQ(started(machine("node", {"npx"})), npx);
    // A home directory with a space, as on Windows under Git Bash.
    EXPECT_EQ(started(machine("a b/ulsp", {"ulsp"})), ulsp);
    EXPECT_EQ(started(machine("a b/bun", {"bunx"})), bunx);
    EXPECT_EQ(started(machine("a b/both", {"bunx", "npx"})), bunx);
    const auto none = started(machine("none", {"other"}));
    EXPECT_NE(none.find("npx"), std::string::npos) << none;
    EXPECT_TRUE(none.ends_with("exit 127\n")) << none;
}
#endif

} // namespace
