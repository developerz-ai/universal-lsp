// dz contract #2 (plan 101 slice 26): developerz.ai parses `explore` text
// with its own regexes. They are copied here verbatim, as data, from
//   developerz.ai packages/review/src/related-context.ts:373-460
//     (BLOCK_HEADER_RE, DEFINITION_RE, CALLERS_TAIL_RE, BACKTICKED_PATH_RE,
//      NUMBERED_RE, GAP_RE, and the parseExplore loop ported below)
//   developerz.ai packages/agent/src/repo-qa.ts:54 (FILE_REF_RE)
// and run over our real output. ECMAScript std::regex matches the JS
// semantics for every construct used; the JS `m` flag of FILE_REF_RE is
// reproduced by matching line by line (the pattern never spans a newline).
// If dz changes a regex, change it here in the same PR as our layout.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <map>
#include <regex>
#include <set>
#include <sstream>

namespace {

const std::regex block_header_re(R"(^\*\*`([^`]+)`\*\*)");
const std::regex definition_re(R"(^- `([^`]+)` \(([^\s():]+):(\d+)\))");
const std::regex callers_tail_re(R"(—\s*\d+\s+callers?\s+in\s+([^;]+))");
const std::regex backticked_path_re(R"(`([^`]+)`)");
const std::regex numbered_re(R"(^(\d+)\t(.*)$)");
const std::regex gap_re(R"(^\.\.\. \(gap\) \.\.\.\s*$)");
const std::regex file_ref_re(R"((?:^|[\s(`'"[])((?:[\w.-]+\/)+[\w.-]+\.[A-Za-z]{1,10}(?::\d+)?))");

struct Numbered {
    int n = 0;
    std::string text;
};

struct Parsed {
    std::map<std::string, std::vector<std::vector<Numbered>>> blocks;
    std::map<std::string, std::vector<std::pair<std::string, int>>> definitions;
    std::vector<std::string> callers;
};

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        out.push_back(line);
    }
    return out;
}

/// dz's parseExplore, line for line.
Parsed parse_explore(const std::string& text) {
    Parsed out;
    std::set<std::string> seen;
    const auto lines = lines_of(text);
    std::size_t i = 0;
    while (i < lines.size()) {
        std::smatch m;
        if (std::regex_search(lines[i], m, definition_re)) {
            out.definitions[m[1]].emplace_back(m[2], std::stoi(m[3]));
            std::smatch tail;
            if (std::regex_search(lines[i], tail, callers_tail_re)) {
                const std::string t = tail[1];
                for (auto it = std::sregex_iterator(t.begin(), t.end(), backticked_path_re);
                     it != std::sregex_iterator(); ++it) {
                    if (seen.insert((*it)[1]).second) {
                        out.callers.push_back((*it)[1]);
                    }
                }
            }
            ++i;
            continue;
        }
        if (!std::regex_search(lines[i], m, block_header_re)) {
            ++i;
            continue;
        }
        const std::string path = m[1];
        std::size_t j = i + 1;
        while (j < lines.size() && lines[j].find_first_not_of(" \t") == std::string::npos) {
            ++j;
        }
        if (j >= lines.size() || !lines[j].starts_with("```")) {
            i = j;
            continue;
        }
        std::vector<std::vector<Numbered>> runs;
        std::vector<Numbered> run;
        for (++j; j < lines.size() && lines[j] != "```"; ++j) {
            std::smatch n;
            if (std::regex_search(lines[j], n, numbered_re)) {
                run.push_back({std::stoi(n[1]), n[2]});
            } else if (std::regex_search(lines[j], gap_re) && !run.empty()) {
                runs.push_back(std::move(run));
                run.clear();
            }
        }
        if (!run.empty()) {
            runs.push_back(std::move(run));
        }
        if (!runs.empty()) {
            out.blocks[path] = std::move(runs);
        }
        i = j + 1;
    }
    return out;
}

std::vector<std::string> citations(const std::string& text) {
    std::vector<std::string> out;
    for (const auto& line : lines_of(text)) {
        for (auto it = std::sregex_iterator(line.begin(), line.end(), file_ref_re);
             it != std::sregex_iterator(); ++it) {
            out.push_back((*it)[1]);
        }
    }
    return out;
}

TEST(EngineMcpDzFormat, TheCopiedRegexesReadDzsOwnSamples) {
    // From developerz.ai packages/review/src/related-context.test.ts:191-192, 280.
    const auto p = parse_explore(
        "- `persistRunText` (apps/runner/src/harness/artifacts.ts:41) — 2 callers in "
        "`apps/runner/src/modes/worker/team/fanout.ts`; tests: "
        "`apps/runner/src/harness/artifacts.test.ts`\n"
        "- `runTeamFanOut` (apps/runner/src/modes/worker/team/fanout.ts:600) — 1 caller in "
        "`apps/runner/src/modes/worker/team/session.ts`\n"
        "- `deepHelper` (packages/x/src/deep.ts:9) — 0 callers\n");
    EXPECT_EQ(p.definitions.size(), 3U);
    EXPECT_EQ(p.callers,
              (std::vector<std::string>{"apps/runner/src/modes/worker/team/fanout.ts",
                                        "apps/runner/src/modes/worker/team/session.ts"}));
}

class EngineMcpDzFormatLive : public ulsp::test::McpFixture {
protected:
    void SetUp() override { start(); }
};

TEST_F(EngineMcpDzFormatLive, ExploreParsesWithDzsRegexes) {
    // Store.get and open_store are named in one file: explore shows only named
    // symbols' source, so this is what puts a gap between two runs.
    const auto r = call("explore", R"({"query":"parseConfig open_store greet Store.get"})");
    ASSERT_FALSE(r.is_error) << r.text;
    const auto p = parse_explore(r.text);

    ASSERT_TRUE(p.definitions.contains("parseConfig")) << r.text;
    EXPECT_EQ(p.definitions.at("parseConfig").front(),
              (std::pair<std::string, int>{"src/config.ts", 2}));
    EXPECT_EQ(p.definitions.at("open_store").front(),
              (std::pair<std::string, int>{"pkg/store.py", 6}));
    EXPECT_EQ(p.definitions.at("greet").front(), (std::pair<std::string, int>{"go/main.go", 3}));
    // Callers, never test files (those sit behind the `;`).
    EXPECT_EQ(std::set<std::string>(p.callers.begin(), p.callers.end()),
              (std::set<std::string>{"src/main.ts", "pkg/service.py", "go/main.go"}))
        << r.text;

    ASSERT_FALSE(p.blocks.empty()) << r.text;
    for (const auto& [path, runs] : p.blocks) {
        // Read-equivalent: every numbered line is the file's line, byte for byte.
        const auto file = ulsp::test::slurp(repo() / path);
        const auto lines = lines_of(file);
        for (const auto& run : runs) {
            for (std::size_t k = 0; k < run.size(); ++k) {
                ASSERT_GE(run[k].n, 1);
                EXPECT_EQ(run[k].text, lines.at(static_cast<std::size_t>(run[k].n - 1))) << path;
                if (k != 0) {
                    EXPECT_EQ(run[k].n, run[k - 1].n + 1) << "a run is contiguous: " << path;
                }
            }
        }
    }
    EXPECT_TRUE(p.blocks.contains("pkg/store.py"));
    EXPECT_GE(p.blocks.at("pkg/store.py").size(), 2U) << "a gap splits the runs\n" << r.text;
}

TEST_F(EngineMcpDzFormatLive, ZeroCallersReadsAsDzExpects) {
    const auto r = call("explore", R"({"query":"restart"})");
    EXPECT_NE(r.text.find("- `restart` (src/log.ts:7) — 0 callers"), std::string::npos) << r.text;
    EXPECT_TRUE(parse_explore(r.text).callers.empty());
}

// Two symbols of one test: the second line does not name it again.
TEST_F(EngineMcpDzFormatLive, ALineThatSaysAsAboveReadsAsDzExpects) {
    const auto r = call("explore", R"({"query":"open_store serve"})");
    EXPECT_NE(r.text.find("; tests: as above  #"), std::string::npos) << r.text;
    const auto p = parse_explore(r.text);
    EXPECT_TRUE(p.definitions.contains("open_store")) << r.text;
    EXPECT_TRUE(p.definitions.contains("serve")) << r.text;
    EXPECT_EQ(p.callers, std::vector<std::string>{"pkg/service.py"}) << r.text;
}

// `Shape` is made and named, `Mode` named alone, `Alone` neither.
TEST_F(EngineMcpDzFormatLive, TheReferencesOfATypeReadAsDzExpects) {
    write_file("paint/shape.py", "class Shape:\n    pass\n\n\nclass Mode:\n    pass\n\n\n"
                                 "class Alone:\n    pass\n");
    write_file("paint/make.py", "from paint.shape import Shape\n\n\n"
                                "def make():\n    return Shape()\n");
    write_file("paint/typed.py", "from paint.shape import Mode, Shape\n\n\n"
                                 "def typed(s: Shape, m: Mode):\n    return s\n");
    (void)call("settle", R"({"timeout_ms":8000})");
    const auto line = [&](const std::string& name, std::string_view starts) {
        const auto r = call("explore", R"({"query":")" + name + R"("})");
        const auto at = r.text.find("- `" + name + "` (paint/shape.py:");
        EXPECT_NE(at, std::string::npos) << r.text;
        const auto one = r.text.substr(at, r.text.find('\n', at) - at);
        EXPECT_NE(one.find(") — " + std::string(starts)), std::string::npos) << one;
        const auto p = parse_explore(one);
        EXPECT_TRUE(p.definitions.contains(name)) << one;
        return p.callers;
    };
    using Files = std::vector<std::string>;
    EXPECT_EQ(line("Shape", "1 caller in `paint/make.py`, 1 reference in `paint/typed.py`"),
              (Files{"paint/make.py", "paint/typed.py"}));
    EXPECT_EQ(line("Mode", "1 reference in `paint/typed.py`"), Files{});
    EXPECT_EQ(line("Alone", "0 references proven, unexplained: "), Files{});
}

TEST_F(EngineMcpDzFormatLive, RepoQaFindsCitations) {
    const auto r = call("explore", R"({"query":"how is the configuration parsed?"})");
    const auto refs = citations(r.text);
    EXPECT_FALSE(refs.empty()) << r.text;
    for (const auto& ref : refs) {
        EXPECT_NE(ref.find('/'), std::string::npos) << ref;
    }
}

} // namespace
