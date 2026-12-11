// docs/engine/cli.md's "Examples" replay here (plan 101 slice 14, "the doc
// examples replay in CI"): every ```console block under that heading is a
// script of `$ ulsp ...` lines, each followed by its exact stdout, run on the
// polyglot fixture after `ulsp init`. A trailing `# exit N` states a non-zero
// exit code. A doc that drifts from the binary fails the build.
#include "cli_fixture.hpp"

#include <fstream>
#include <sstream>

namespace ulsp::test {
namespace {

struct Example {
    std::size_t line = 0; // in the doc, 1-based
    std::vector<std::string> args;
    int exit = 0;
    std::string expected;
};

/// Shell-like words: whitespace splits, 'single quotes' group.
std::vector<std::string> words(std::string_view text) {
    std::vector<std::string> out;
    std::string word;
    bool quoted = false;
    bool any = false;
    for (const char c : text) {
        if (c == '\'') {
            quoted = !quoted;
            any = true;
        } else if (!quoted && (c == ' ' || c == '\t')) {
            if (any) {
                out.push_back(word);
            }
            word.clear();
            any = false;
        } else {
            word += c;
            any = true;
        }
    }
    if (any) {
        out.push_back(word);
    }
    return out;
}

std::vector<Example> examples(const fs::path& doc) {
    std::ifstream in(doc);
    std::vector<Example> out;
    std::string line;
    std::size_t number = 0;
    bool section = false;
    bool block = false;
    while (std::getline(in, line)) {
        ++number;
        if (line.ends_with('\r')) {
            line.pop_back();
        }
        if (line.starts_with("## ")) {
            section = line.starts_with("## Examples");
            continue;
        }
        if (!section) {
            continue;
        }
        if (line.starts_with("```")) {
            block = !block && line == "```console";
            continue;
        }
        if (!block) {
            continue;
        }
        if (line.starts_with("$ ")) {
            Example e;
            e.line = number;
            std::string command = line.substr(2);
            if (const auto hash = command.find("  # exit "); hash != std::string::npos) {
                e.exit = std::stoi(command.substr(hash + 9));
                command.resize(hash);
            }
            e.args = words(command);
            out.push_back(std::move(e));
        } else if (!out.empty()) {
            out.back().expected += line + "\n";
        }
    }
    return out;
}

/// Markdown tooling strips trailing whitespace (a diff's blank context line is
/// one space), so lines compare without it.
std::string rstrip_lines(std::string_view text) {
    std::string out;
    while (!text.empty()) {
        const auto nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) {
            line.remove_suffix(1);
        }
        out.append(line);
        if (nl == std::string_view::npos) {
            break;
        }
        out += '\n';
        text.remove_prefix(nl + 1);
    }
    return out;
}

class CliDocExamples : public CliFixture {
protected:
    void SetUp() override { ASSERT_EQ(run({"init", "--no-marker"}).exit, cli::Exit::ok); }
};

TEST_F(CliDocExamples, ParsesCrLfConsoleBlocks) {
    const auto doc = scratch_.path() / "example.md";
    spit(doc, "## Examples\r\n\r\n```console\r\n$ ulsp --version\r\nversion\r\n```\r\n");
    const auto parsed = examples(doc);
    ASSERT_EQ(parsed.size(), 1U);
    EXPECT_EQ(parsed[0].args, (std::vector<std::string>{"ulsp", "--version"}));
    EXPECT_EQ(parsed[0].expected, "version\n");
}

TEST_F(CliDocExamples, EveryExampleInCliMdReplays) {
    const auto all = examples(ULSP_CLI_DOC);
    ASSERT_GE(all.size(), 5U) << "no examples found under `## Examples` in " << ULSP_CLI_DOC;
    for (const auto& e : all) {
        ASSERT_FALSE(e.args.empty());
        ASSERT_EQ(e.args.front(), "ulsp") << "cli.md:" << e.line;
        const std::vector<std::string_view> args(e.args.begin() + 1, e.args.end());
        const auto r = run(args);
        EXPECT_EQ(static_cast<int>(r.exit), e.exit) << "cli.md:" << e.line << "\n" << r.err;
        EXPECT_EQ(rstrip_lines(r.out), e.expected)
            << "cli.md:" << e.line << ": the doc and the binary disagree";
    }
}

} // namespace
} // namespace ulsp::test
