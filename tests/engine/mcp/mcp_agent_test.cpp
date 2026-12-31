// The agent power tools (plan 101 slice 21) through a real McpServer:
// changes_since (F5), trace_to_symbols (F7), map architecture with declared
// layers (F6) and map unreferenced (F8). Goldens in fixtures/agent/
// (ULSP_UPDATE_GOLDEN=1 rewrites them; review the diff).
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

namespace {

using ulsp::test::McpFixture;

class EngineMcpAgent : public McpFixture {
protected:
    void SetUp() override { start(); }

    std::uint64_t epoch() { return session_->workspace("").latest()->status().epoch; }
};

TEST_F(EngineMcpAgent, ChangesSinceListsPerDefinitionChanges) {
    const auto before = epoch();
    const auto none = call("changes_since", R"({"epoch":)" + std::to_string(before) + "}");
    EXPECT_FALSE(none.is_error) << none.text;
    EXPECT_NE(none.text.find("summary: 0 definitions changed since epoch"), std::string::npos)
        << none.text;

    write_file("src/config.ts",
               "/** Parses the configuration file at `path`. */\n"
               "export function parseConfig(path: string, strict: boolean): Config {\n"
               "  return { path, verbose: defaults().verbose };\n"
               "}\n\n"
               "export function defaults(): Config {\n"
               "  return { path: \"/\", verbose: false };\n"
               "}\n\n"
               "export function added(): void {}\n\n"
               "export interface Config {\n  path: string;\n  verbose: boolean;\n}\n");
    const auto settled = call("settle", R"({"timeout_ms":8000})");
    ASSERT_NE(settled.text.find("changed: src/config.ts"), std::string::npos) << settled.text;
    const auto r = call("changes_since", R"({"epoch":)" + std::to_string(before) + "}");
    EXPECT_FALSE(r.is_error) << r.text;
    expect_golden("agent/changes_since.txt", r.text);

    const auto too_old = call("changes_since", R"({"epoch":0})");
    EXPECT_FALSE(too_old.is_error) << too_old.text;
    EXPECT_NE(too_old.text.find("status: not_found"), std::string::npos) << too_old.text;
    EXPECT_TRUE(call("changes_since", R"({})").is_error);

    // A page is read from the range its cursor was issued for: a cursor alone
    // is refused, and a pinned `until` past this snapshot names no history.
    const std::string e = std::to_string(before);
    EXPECT_TRUE(call("changes_since", R"({"epoch":)" + e + R"(,"cursor":"p1"})").is_error);
    const auto pinned =
        call("changes_since", R"({"epoch":)" + e + R"(,"until":)" + std::to_string(before + 1000) +
                                  R"(,"cursor":"p1"})");
    EXPECT_NE(pinned.text.find("status: not_found"), std::string::npos) << pinned.text;
}

TEST_F(EngineMcpAgent, ChangesSinceNextPageKeepsItsOriginalEpoch) {
    const auto before = epoch();
    std::string definitions;
    for (int i = 100; i < 301; ++i) {
        definitions += "def f" + std::to_string(i) + "():\n    pass\n";
    }
    write_file("defs.py", definitions);
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto first = call("changes_since", R"({"epoch":)" + std::to_string(before) + "}");
    ASSERT_FALSE(first.is_error) << first.text;
    EXPECT_NE(first.text.find("201 definitions changed"), std::string::npos) << first.text;
    const std::string_view prefix = "next: changes_since ";
    const auto next = first.text.find(prefix);
    ASSERT_NE(next, std::string::npos) << first.text;
    const auto start = next + prefix.size();
    const auto args = first.text.substr(start, first.text.find('\n', start) - start);

    const auto first_epoch = epoch();
    write_file("later.py", "def later():\n    pass\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    ASSERT_GT(epoch(), first_epoch);
    const auto second = call("changes_since", args);
    ASSERT_FALSE(second.is_error) << second.text;
    EXPECT_NE(second.text.find("201 definitions changed"), std::string::npos) << second.text;
    EXPECT_NE(second.text.find("added  function f300"), std::string::npos) << second.text;
    EXPECT_EQ(second.text.find("later"), std::string::npos) << second.text;
}

// A definition cut from one file and pasted into another is one `moved` line,
// not a removal and an addition; a rename of a trivial body (`return 7`) is
// still both, and both keep their own handles (ADR 0009).
TEST_F(EngineMcpAgent, ChangesSincePairsADefinitionMovedToAnotherFile) {
    const std::string helper = "def carried(x):\n    return x + 41\n";
    write_file("pkg/old_home.py",
               "def stays():\n    return 0\n\n\n" + helper + "\n\ndef old_name():\n    return 7\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto before = epoch();
    const auto old_handle = call("search", R"({"query":"carried"})").text;

    write_file("pkg/old_home.py", "def stays():\n    return 0\n\n\n"
                                  "def new_name():\n    return 7\n");
    write_file("pkg/new_home.py", "import os\n\n\n" + helper);
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto r = call("changes_since", R"({"epoch":)" + std::to_string(before) + "}");
    ASSERT_FALSE(r.is_error) << r.text;
    EXPECT_NE(r.text.find("summary: 3 definitions changed since epoch " + std::to_string(before) +
                          ": 1 added, 1 removed, 0 signature, 0 body, 1 moved\n"),
              std::string::npos)
        << r.text;
    const auto moved =
        r.text.find("moved  function carried (pkg/old_home.py:5 → pkg/new_home.py:4) #");
    ASSERT_NE(moved, std::string::npos) << r.text;
    EXPECT_NE(r.text.find("added  function new_name (pkg/old_home.py:5) #"), std::string::npos)
        << r.text;
    EXPECT_NE(r.text.find("removed  function old_name (pkg/old_home.py:"), std::string::npos)
        << r.text;
    EXPECT_EQ(r.text.find("removed  function carried"), std::string::npos) << r.text;
    EXPECT_EQ(r.text.find("added  function carried"), std::string::npos) << r.text;

    // The move is a report: the handle is the new key's, not the old one's.
    const auto at = moved + std::string("moved  function carried (pkg/old_home.py:5 → "
                                        "pkg/new_home.py:4) ")
                                .size();
    const auto new_handle = r.text.substr(at, r.text.find('\n', at) - at);
    EXPECT_EQ(old_handle.find(new_handle), std::string::npos) << old_handle << "\n" << r.text;
}

// A rename is one `renamed` line, old name to new, old place to new, at the
// new key's handle (issue #362); a rename that also edited the body is not.
TEST_F(EngineMcpAgent, ChangesSincePairsARenamedDefinition) {
    const std::string body = "(items):\n    total = 0\n    for item in items:\n"
                             "        total += weigh(item)\n    return total\n";
    const std::string other = "(rows):\n    seen = set()\n    for row in rows:\n"
                              "        seen.add(row.key)\n    return sorted(seen)\n";
    write_file("pkg/sums.py", "def weigh_all" + body + "\n\ndef unique_keys" + other);
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto before = epoch();

    std::string edited = other;
    edited.replace(edited.find("sorted"), 6, "list");
    write_file("pkg/sums.py", "import os\n\n\ndef keys_of" + edited);
    write_file("pkg/totals.py", "def sum_weights" + body);
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto r = call("changes_since", R"({"epoch":)" + std::to_string(before) + "}");
    ASSERT_FALSE(r.is_error) << r.text;
    EXPECT_NE(r.text.find("summary: 3 definitions changed since epoch " + std::to_string(before) +
                          ": 1 added, 1 removed, 0 signature, 0 body, 1 renamed\n"),
              std::string::npos)
        << r.text;
    EXPECT_NE(r.text.find("renamed  function weigh_all → sum_weights (pkg/sums.py:1 → "
                          "pkg/totals.py:1) #"),
              std::string::npos)
        << r.text;
    EXPECT_NE(r.text.find("removed  function unique_keys (pkg/sums.py:8)"), std::string::npos)
        << r.text;
    EXPECT_NE(r.text.find("added  function keys_of (pkg/sums.py:4) #"), std::string::npos)
        << r.text;
}

TEST_F(EngineMcpAgent, TraceToSymbols) {
    const auto r = call("trace_to_symbols",
                        R"({"trace":"Traceback (most recent call last):\n)"
                        R"(  File \"/srv/app/tests/test_service.py\", line 5, in test_serve\n)"
                        R"(  File \"/srv/app/pkg/service.py\", line 6, in serve\n)"
                        R"(  File \"/srv/app/pkg/store.py\", line 3, in get\n)"
                        R"(  File \"/usr/lib/python3.12/json/decoder.py\", line 9\n"})");
    EXPECT_FALSE(r.is_error) << r.text;
    expect_golden("agent/trace.txt", r.text);
    const auto none = call("trace_to_symbols", R"({"trace":"no frames here"})");
    EXPECT_NE(none.text.find("status: not_found"), std::string::npos) << none.text;
}

// An edit after the crash: `serve` is reported, and not what is at its old line now.
TEST_F(EngineMcpAgent, ATraceOfATextThatIsNoMoreSaysSo) {
    const auto r = call("trace_to_symbols",
                        R"({"trace":"Traceback (most recent call last):\n)"
                        R"(  File \"/srv/app/pkg/store.py\", line 7, in get\n)"
                        R"(  File \"/srv/app/pkg/store.py\", line 3, in fetch\n)"
                        R"(  File \"/srv/app/pkg/store.py\", line 900, in open_store\n"})");
    // No definition is called `fetch`: a runtime has names of its own, so that shows nothing for
    // sure.
    EXPECT_NE(r.text.find(", 2 not of its file as it is, 1 perhaps not of its file as it is\n"),
              std::string::npos)
        << r.text;
    EXPECT_NE(r.text.find("    not the text that ran: the trace says `get`, and at that line is "
                          "function open_store (pkg/store.py:6)"),
              std::string::npos)
        << r.text;
    EXPECT_NE(r.text.find("    in method Store.get (pkg/store.py:2)"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("    the trace says `fetch`, as no definition of this file is called"),
              std::string::npos)
        << r.text;
    EXPECT_NE(r.text.find("    not the text that ran: the file has "), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("    in function open_store (pkg/store.py:6)"), std::string::npos)
        << r.text;
}

TEST_F(EngineMcpAgent, ArchitectureReportsDeclaredLayerViolations) {
    ulsp::test::spit(repo() / "ulsp.toml", "[layers.app]\n"
                                           "paths = [\"src/main.ts\"]\n"
                                           "may_use = [\"util\"]\n"
                                           "[layers.util]\n"
                                           "paths = [\"src/log.ts\", \"src/config.ts\"]\n");
    const auto r = call("map", R"({"mode":"architecture"})");
    EXPECT_FALSE(r.is_error) << r.text;
    expect_golden("agent/architecture_layers.txt", r.text);
}

TEST_F(EngineMcpAgent, MapUnreferenced) {
    write_file("pkg/unused.py", "def helper():\n    return 1\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto r = call("map", R"({"mode":"unreferenced"})");
    EXPECT_FALSE(r.is_error) << r.text;
    expect_golden("agent/unreferenced.txt", r.text);
}

} // namespace
