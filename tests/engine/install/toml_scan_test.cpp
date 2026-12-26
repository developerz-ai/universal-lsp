// Where `ulsp install --client codex` may append its table: every spelling of a table
// that is there already, and what no table can be added to.
#include "install/toml_scan.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using ulsp::install::detail::place_for_table;
using State = ulsp::install::detail::TomlPlace::State;

const std::vector<std::string> kTable{"mcp_servers", "ulsp"};

struct Case {
    std::string text;
    State state;
    std::size_t line = 0;
};

TEST(EngineInstallToml, FindsATableInEverySpelling) {
    const std::vector<Case> cases{
        {"", State::open},
        {"model = \"x\"\n", State::open},
        {"[mcp_servers]\n[mcp_servers.docs]\ncommand = \"d\"\n", State::open},
        {"mcp_servers.docs.command = \"d\"\n", State::open},
        {"[mcp_servers]\ndocs = { command = \"d\" }\n", State::open},
        {"# [mcp_servers.ulsp]\nnote = \"\"\"\n[mcp_servers.ulsp]\n\"\"\"\n", State::open},
        {"note = '''\n[mcp_servers.ulsp]''''\n", State::open},
        {"[profiles.work]\nmcp_servers = { ulsp = {} }\n", State::open},
        {"list = [ # one\n  [1, 2], { ulsp = 1 },\n]\n[other.ulsp]\n", State::open},
        {"[[hooks]]\nmcp_servers = 1\r\n", State::open},
        // A table below it says nothing of the table itself, which may come after.
        {"[mcp_servers.ulsp.env]\nA = \"b\"\n", State::open},
        {"[mcp_servers.ulsp.tools.explore]\nulsp = { ulsp = 1 }\n", State::open},
        {"[[mcp_servers.ulsp.hooks]]\nat = 1\n", State::open},

        {"[mcp_servers.ulsp]\n", State::defined, 1},
        {"\n [ mcp_servers . \"ulsp\" ] # mine\n", State::defined, 2},
        {"['mcp_servers'.\"\\u0075lsp\"]\r\n", State::defined, 1},
        {"[mcp_servers.ulsp.env]\nA = \"b\"\n[mcp_servers.ulsp]\n", State::defined, 3},
        {"[mcp_servers]\nulsp.env.A = \"b\"\n", State::defined, 2},
        {"mcp_servers.ulsp.command = \"x\"\n", State::defined, 1},
        {"[mcp_servers]\n\"ulsp\".command = \"x\"\n", State::defined, 2},
        {"[mcp_servers]\nulsp = { command = \"x\" }\n", State::defined, 2},
        {"mcp_servers = { docs = {}, ulsp = { command = \"x\" } }\n", State::defined, 1},
        {"\xEF\xBB\xBFmcp_servers = { ulsp.command = \"x\" }\n", State::defined, 1},

        {"a = 1\nmcp_servers = { docs = { args = [\"}\"] } }\n", State::closed, 2},
        {"\"mcp_servers\" = {}", State::closed, 1},
        {"[[mcp_servers]]\nname = \"docs\"\n", State::closed, 1},
    };
    for (const Case& c : cases) {
        const auto found = place_for_table(c.text, kTable);
        ASSERT_TRUE(found) << c.text << found.error().what();
        EXPECT_EQ(found.value().state, c.state) << c.text;
        EXPECT_EQ(found.value().line, c.line) << c.text;
    }
}

TEST(EngineInstallToml, AFileThatCannotBeReadNamesTheLine) {
    for (const char* text :
         {"a = 1\nb", "a = 1\n[open", "a = 1\nb = \"no end\n", "a = 1\nb = [1, 2\n",
          "a = 1\nb = '''no end", "a = 1\nb =", "a = 1\nb = { c = 1", "a = 1\nb = {} c = 2",
          "a = 1\n= 2", "a = 1\n[[b]", "a = 1\nb = \"\\"}) {
        const auto found = place_for_table(text, kTable);
        ASSERT_FALSE(found) << text;
        EXPECT_NE(found.error().problem().find("line "), std::string::npos)
            << text << found.error().what();
    }
    EXPECT_FALSE(place_for_table("a = " + std::string(100'000, '['), kTable));
}

} // namespace
