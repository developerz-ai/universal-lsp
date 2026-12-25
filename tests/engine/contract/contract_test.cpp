// What people and programs build on, recorded (docs/engine/stability.md): the MCP tools
// with their arguments, defaults and frame, and the command line with its flags, defaults
// and exit codes. The JSON of each command is in cli_json_test.cpp.
#include "../mcp/mcp_fixture.hpp"
#include "recorded.hpp"

#include <cstdlib>
#include <regex>
#include <set>
#include <sstream>

namespace ulsp::test {
namespace {

fs::path golden(const char* name) {
    return fs::path(ULSP_CLI_GOLDEN) / name;
}

std::string written(const rpc::JsonValue& value) {
    rpc::MutDoc doc;
    return doc.write(doc.copy(value));
}

class Contract : public McpFixture {
protected:
    /// tools/list's `result`.
    rpc::JsonValue tools() {
        return rpc::JsonDoc::parse(request("tools/list", "{}")).root().require("result");
    }
};

TEST_F(Contract, TheToolsAndTheirArguments) {
    start(false);
    expect_recorded(golden("mcp_tools.json"), written(tools()));
}

// What a session pays before it asks anything: the names, descriptions and schemas a host
// puts before the model. Annotations go to the host alone, which adds its own framing.
TEST_F(Contract, WhatTheModelReadsOfTheToolListStaysSmall) {
    start(false);
    std::size_t bytes = 0;
    for (const auto& tool : tools().require("tools").elements()) {
        for (const char* part : {"name", "description", "inputSchema"}) {
            bytes += written(tool.require(part)).size();
        }
    }
    constexpr std::size_t most_tokens = 3000;
    EXPECT_LE(render::estimate_tokens(bytes), most_tokens) << bytes << " bytes";
}

TEST_F(Contract, TheCommandLine) {
    const auto help = run({"help", "--json"});
    ASSERT_EQ(help.exit, cli::Exit::ok) << help.err;
    expect_recorded(golden("cli.json"), written(help.json().root().require("data")));
}

/// Each command's `--help`, word for word, under its group; then the exit codes.
std::string reference() {
    std::string out;
    std::string_view group;
    std::string_view whole; // the verb whose help has its subcommands' too
    for (const cli::Command& c : cli::commands()) {
        if (c.verb == whole) {
            continue;
        }
        whole = c.sub.empty() ? c.verb : std::string_view();
        if (c.group != group) {
            group = c.group;
            out += "\n### " + std::string(group) + "\n";
        }
        out += "\n#### `" + c.name() + "`\n\n```text\n" + cli::help_text(c.name()) + "```\n";
    }
    out += "\n### Exit codes\n\n| Code | `status` | Meaning |\n| ---- | -------- | ------- |\n";
    for (const cli::ExitCode& code : cli::exit_codes()) {
        out += "| " + std::to_string(static_cast<int>(code.code)) + " | `" +
               std::string(code.status) + "` | " + std::string(code.meaning) + " |\n";
    }
    return out;
}

/// The cells of a table line up in the file and not here.
std::string without_padding(const std::string& text) {
    std::string out;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        if (line.starts_with("| ")) {
            line = std::regex_replace(line, std::regex(" +"), " ");
            line = std::regex_replace(line, std::regex("-+"), "-");
        }
        out += line + "\n";
    }
    return out;
}

TEST_F(Contract, ThePageOfTheCommandLineIsItsHelp) {
    constexpr std::string_view marker = "`bin/dev golden contract` rewrites it.\n";
    const std::string page = slurp(ULSP_CLI_DOC);
    const auto at = page.find(marker);
    ASSERT_NE(at, std::string::npos) << ULSP_CLI_DOC << " has no Reference section";
    const std::string before = page.substr(0, at + marker.size());
    if (std::getenv("ULSP_UPDATE_GOLDEN") != nullptr) { // NOLINT(concurrency-mt-unsafe)
        spit(ULSP_CLI_DOC, before + reference());
        return;
    }
    EXPECT_EQ(without_padding(page.substr(before.size())), without_padding(reference()))
        << "run `bin/dev golden contract`";
}

// The table names the tool that answers the same question: agents without MCP find it so.
TEST_F(Contract, ACommandsToolExists) {
    start(false);
    std::set<std::string> names;
    for (const auto& tool : tools().require("tools").elements()) {
        names.emplace(tool.require("name").as_string());
    }
    for (const cli::Command& c : cli::commands()) {
        EXPECT_TRUE(c.tool.empty() || names.contains(std::string(c.tool))) << c.name();
    }
}

/// The words before the first colon of each line up to the first blank one, and of the
/// lines after it that are `cause:`, `fix:`, `retry:` or `next:`, each once.
std::vector<std::string> frame_keys(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    bool head = true;
    for (std::string line; std::getline(in, line);) {
        head = head && !line.empty();
        const auto key = line.substr(0, line.find(':'));
        const bool frame =
            head || key == "cause" || key == "fix" || key == "retry" || key == "next";
        if (frame && (out.empty() || out.back() != key)) {
            out.push_back(key);
        }
    }
    return out;
}

TEST_F(Contract, TheFrameOfAnAnswerAndOfAnError) {
    using Keys = std::vector<std::string>;
    start();
    const Keys answer{"status", "summary", "index", "next"};
    EXPECT_EQ(frame_keys(call("symbol", R"({"handle":"no_such_symbol_here"})").text), answer);
    const Keys error{"status", "summary", "cause", "fix", "retry"};
    EXPECT_EQ(frame_keys(call("search", R"({"query":"x","kind":"sasquatch"})").text), error);
    EXPECT_EQ(frame_keys(call("symbol", "{}").text), error);
    EXPECT_EQ(frame_keys(call("status", R"({"projectPath":"/no/such/dir"})").text), error);
}

// What stability.md promises is all there is, and all of it.
TEST_F(Contract, TheFrameKeysAreTheOnesPromised) {
    render::Frame frame;
    frame.summary = "x";
    frame.freshness = "epoch 1";
    frame.root = "/srv/repo";
    frame.problem = "ulsp.toml: broken";
    frame.retry_after_s = 1;
    frame.next.push_back({"settle", {}});
    const core::ConfigError failure("seam", "problem", "fix");
    std::set<std::string> written;
    for (const auto& text :
         {render::render(frame), mcp::error_text(failure, std::chrono::seconds{2})}) {
        for (auto& key : frame_keys(text)) {
            written.insert(std::move(key));
        }
    }
    const std::string doc = slurp(ULSP_STABILITY_DOC);
    const std::string before = "the frame keys (";
    const auto at = doc.find(before);
    ASSERT_NE(at, std::string::npos);
    const std::string list = doc.substr(at, doc.find(')', at) - at);
    std::set<std::string> promised;
    const std::regex word("`([a-z_]+)`");
    for (std::sregex_iterator it(list.begin(), list.end(), word), end; it != end; ++it) {
        promised.insert((*it)[1]);
    }
    EXPECT_EQ(written, promised);
}

// Scripts branch on these: 0 yes, 1 no, 2 you, 3 the index, 4 us.
TEST_F(Contract, ExitCodes) {
    using cli::Exit;
    EXPECT_EQ(run({"status"}).exit, Exit::unusable) << "nothing indexed yet";
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    EXPECT_EQ(run({"status", "--strict"}).exit, Exit::ok);
    EXPECT_EQ(run({"symbol", "no_such_symbol_here"}).exit, Exit::verdict_false);
    EXPECT_EQ(run({"symbol"}).exit, Exit::usage);
    spit(repo() / "ulsp.toml", "[wach]\n");
    EXPECT_EQ(run({"sync"}).exit, Exit::unusable) << "a config file nobody can index by";
    const auto json = run({"symbol", "--json"});
    EXPECT_EQ(json.exit, Exit::usage);
    EXPECT_EQ(json.json().root().require("status").as_string(), "usage");
}

} // namespace
} // namespace ulsp::test
