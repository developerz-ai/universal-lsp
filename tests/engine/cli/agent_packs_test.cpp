// packaging/agents/ names tools and verbs in prose an agent reads. A rename
// that leaves a pack pointing at a dead name would teach every agent a call
// that fails, so every name is checked against the real tool registry and the
// real CLI help, and every config file must parse and say what we install.
#include "analysis/parse/language_registry.hpp"
#include "cli_fixture.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/watch/null_watcher.hpp"
#include "workspace/toml_lite.hpp"

#include <regex>
#include <set>

namespace ulsp::test {
namespace {

/// Backticked bare words in the packs that are argument names or other
/// programs, not ulsp tools or verbs.
const std::set<std::string> not_ulsp_names{"apply", "cwd",     "def",   "diff", "function",
                                           "ulsp",  "handles", "query", "rg",   "timeout"};

class AgentPacks : public CliFixture {
protected:
    static fs::path packs() { return ULSP_AGENT_PACKS; }

    std::set<std::string> tool_names() {
        session::RegistryOptions options;
        options.host.registry = &analysis::parse::LanguageRegistry::builtin();
        options.host.clock = &clock_;
        options.host.cache_env = cache_env();
        options.host.watcher = [](const fs::path&) {
            return std::make_unique<watch::NullWatcher>();
        };
        session::WorkspaceRegistry workspaces(std::move(options));
        const session::ProcessInfo process{"runner", 0, clock_.now(), &clock_};
        session::Session workspace_session(workspaces, repo().string(), process);
        const auto registry = mcp::code_tools(workspace_session, clock_);
        std::set<std::string> out;
        for (const auto& e : registry.entries()) {
            out.insert(e.spec.name);
        }
        return out;
    }

    /// `ulsp <word>` heads of the help text: the verbs plus serve, hook, --version.
    std::set<std::string> cli_words() {
        const auto help = run({"--help"});
        std::set<std::string> out;
        const std::regex head(R"(^  ulsp (\S+))", std::regex::multiline);
        for (auto it = std::sregex_iterator(help.out.begin(), help.out.end(), head);
             it != std::sregex_iterator(); ++it) {
            out.insert((*it)[1]);
        }
        return out;
    }

    static std::vector<fs::path> files() {
        std::vector<fs::path> out;
        for (const auto& e : fs::recursive_directory_iterator(packs())) {
            if (e.is_regular_file()) {
                out.push_back(e.path());
            }
        }
        std::sort(out.begin(), out.end());
        return out;
    }
};

TEST_F(AgentPacks, EveryNamedToolAndVerbExists) {
    const auto tools = tool_names();
    const auto verbs = cli_words();
    ASSERT_TRUE(tools.contains("explore"));
    ASSERT_TRUE(verbs.contains("explore") && verbs.contains("hook"));
    const std::regex ticked("`([^`\n]+)`");
    const std::regex mcp_name(R"(mcp__ulsp__([A-Za-z0-9_]+))");
    const std::regex bare("^[a-z]+(_[a-z]+)*$");
    // Every `ulsp <verb>` in a span, pipeline stages included.
    // The whole token after `ulsp`, so `ulsp explore_typo` and `ulsp explore:x` fail;
    // only a trailing prose colon (`ulsp hook:` in a sentence) is not part of it.
    const std::regex command(R"((?:^|[|;&(]\s*)ulsp ([^\s|;&)'"]+?):?(?=$|[\s|;&)'"]))");
    std::size_t checked = 0;
    for (const auto& file : files()) {
        const std::string text = slurp(file);
        for (auto it = std::sregex_iterator(text.begin(), text.end(), mcp_name);
             it != std::sregex_iterator(); ++it, ++checked) {
            EXPECT_TRUE(tools.contains((*it)[1])) << file << ": no MCP tool " << (*it)[0];
        }
        for (auto it = std::sregex_iterator(text.begin(), text.end(), ticked);
             it != std::sregex_iterator(); ++it) {
            const std::string word = (*it)[1];
            bool invocation = false;
            for (auto c = std::sregex_iterator(word.begin(), word.end(), command);
                 c != std::sregex_iterator(); ++c, ++checked) {
                invocation = true;
                EXPECT_TRUE(verbs.contains((*c)[1])) << file << ": no CLI verb in `" << word << "`";
            }
            if (invocation) {
                continue;
            }
            if (std::regex_match(word, bare) && !not_ulsp_names.contains(word)) {
                ++checked;
                EXPECT_TRUE(tools.contains(word) || verbs.contains(word))
                    << file << ": `" << word << "` is neither a tool nor a verb (if it is an "
                    << "argument or another program, add it to not_ulsp_names)";
            }
        }
    }
    EXPECT_GT(checked, 30U); // the scan saw the packs, not an empty directory
}

TEST_F(AgentPacks, ClaudeCodeHookIsTheFailOpenVerbOnGrepAndGlob) {
    const auto doc = rpc::JsonDoc::parse(slurp(packs() / "claude-code/hooks.json"));
    const auto groups = doc.root().require("hooks").require("PreToolUse").elements();
    ASSERT_EQ(groups.size(), 1U);
    EXPECT_EQ(groups[0].require("matcher").as_string(), "Grep|Glob");
    const auto hooks = groups[0].require("hooks").elements();
    ASSERT_EQ(hooks.size(), 1U);
    EXPECT_EQ(hooks[0].require("type").as_string(), "command");
    EXPECT_EQ(hooks[0].require("command").as_string(), "ulsp hook pre-tool-use");
    const auto timeout = hooks[0].require("timeout").as_int(); // seconds: a backstop
    EXPECT_GE(timeout, 1);
    EXPECT_LE(timeout, 5);
}

TEST_F(AgentPacks, McpServerEntriesRunTheRunner) {
    const auto doc = rpc::JsonDoc::parse(slurp(packs() / "claude-code/mcp.json"));
    const auto server = doc.root().require("mcpServers").require("ulsp");
    EXPECT_EQ(server.require("command").as_string(), "ulsp");
    std::vector<std::string> args;
    for (const auto& a : server.require("args").elements()) {
        args.emplace_back(a.as_string());
    }
    EXPECT_EQ(args, (std::vector<std::string>{"serve", "--mcp", "--no-daemon"}));
    // A strict parse: a duplicate table or key is an error, not a pass.
    const auto codex =
        workspace::toml::parse(slurp(packs() / "codex/config.toml"), "codex/config.toml");
    EXPECT_EQ(codex.size(), 2U); // the root table and [mcp_servers.ulsp]
    const auto table = codex.find("mcp_servers.ulsp");
    ASSERT_NE(table, codex.end());
    EXPECT_EQ(table->second.entries.size(), 2U);
    const auto* command = table->second.find("command");
    const auto* codex_args = table->second.find("args");
    ASSERT_TRUE(command != nullptr && codex_args != nullptr);
    EXPECT_EQ(std::get<std::string>(command->value), "ulsp");
    EXPECT_EQ(std::get<std::vector<std::string>>(codex_args->value), args);
}

} // namespace
} // namespace ulsp::test
