// `ulsp hook pre-tool-use` in-process: Claude Code's PreToolUse JSON on stdin,
// the hint JSON (or nothing) on stdout, and never exit 2 — Claude Code reads
// exit 2 from a PreToolUse hook as "block this call". Fail open, always.
#include "cli_fixture.hpp"

#include <array>
#include <istream>
#include <streambuf>

namespace ulsp::test {
namespace {

using cli::Exit;

std::string event(std::string_view tool, std::string_view pattern, const fs::path& cwd,
                  std::string_view path = {}) {
    rpc::MutDoc doc;
    const auto root = doc.object();
    doc.set(root, "session_id", doc.string("s1"));
    doc.set(root, "hook_event_name", doc.string("PreToolUse"));
    doc.set(root, "cwd", doc.string(cwd.string()));
    doc.set(root, "tool_name", doc.string(tool));
    const auto input = doc.object();
    doc.set(input, "pattern", doc.string(pattern));
    if (!path.empty()) {
        doc.set(input, "path", doc.string(path));
    }
    doc.set(root, "tool_input", input);
    return doc.write(root);
}

class CliHook : public CliFixture {
protected:
    void SetUp() override { ASSERT_EQ(run({"init"}).exit, Exit::ok); }

    CliRun hook(const std::string& stdin_text) {
        return run({"hook", "pre-tool-use"}, stdin_text, scratch_.path());
    }

    static std::string context(const CliRun& r) {
        const auto doc = r.json();
        return std::string(
            doc.root().require("hookSpecificOutput").require("additionalContext").as_string());
    }
};

TEST_F(CliHook, GrepForADefinedNameGetsTheDefinitionsAndTheOneCall) {
    const auto r = hook(event("Grep", R"(\bparseConfig\b)", repo()));
    EXPECT_EQ(r.exit, Exit::ok);
    expect_golden("hook_grep.txt", context(r));
}

TEST_F(CliHook, AnswersFromTheSymbolTableAloneNeverDecodingFacts) {
    // The facts segments are what a full load decodes (~300 ms on a large
    // repo); the hook must not need them.
    std::size_t removed = 0;
    for (const auto& entry : fs::directory_iterator(cache_dir())) {
        if (entry.path().filename().string().starts_with("facts-")) {
            fs::remove(entry.path());
            ++removed;
        }
    }
    ASSERT_GE(removed, 1U);
    const auto r = hook(event("Grep", R"(\bparseConfig\b)", repo()));
    EXPECT_EQ(r.exit, Exit::ok);
    expect_golden("hook_grep.txt", context(r));
}

TEST_F(CliHook, GlobUsesTheFileNameWords) {
    const auto r = hook(event("Glob", "**/open_store*", repo()));
    EXPECT_EQ(r.exit, Exit::ok);
    EXPECT_NE(
        context(r).find("`open_store` is defined at\n  function \"open_store\" \"pkg/store.py:"),
        std::string::npos);
}

TEST_F(CliHook, AWorkspaceSubdirectoryFindsTheIndexAbove) {
    const auto r = hook(event("Grep", "parseConfig", repo() / "src"));
    EXPECT_EQ(r.exit, Exit::ok);
    EXPECT_NE(context(r).find("src/config.ts:"), std::string::npos);
    // A bare `ulsp explore` there would look for an index at src/: name the root.
    const auto root = fs::canonical(repo()).string();
#if defined(_WIN32)
    const auto operand = "'" + root + "'"; // backslashes require quoting
#else
    const auto& operand = root;
#endif
    EXPECT_NE(context(r).find("`ulsp explore parseConfig --root " + operand + "`"),
              std::string::npos);
}

TEST_F(CliHook, TheToolsOwnPathPicksTheIndex) {
    // Relative to the event's cwd: from an unindexed cwd into the repo...
    const auto in_repo = hook(event("Grep", "parseConfig", scratch_.path(), "repo/src"));
    EXPECT_NE(context(in_repo).find("src/config.ts:"), std::string::npos);
    // ...and from the repo out to a directory with no index: no hint.
    const auto elsewhere = hook(event("Grep", "parseConfig", repo(), xdg().string()));
    EXPECT_EQ(elsewhere.out, "");
}

/// An endless stdin that counts what the reader took.
class EndlessInput final : public std::streambuf {
public:
    std::size_t served() const noexcept { return served_; }

protected:
    int_type underflow() override {
        served_ += chunk_.size();
        setg(chunk_.data(), chunk_.data(), chunk_.data() + chunk_.size());
        return traits_type::to_int_type(chunk_.front());
    }

private:
    std::array<char, 4096> chunk_ = filled();
    std::size_t served_ = 0;

    static std::array<char, 4096> filled() {
        std::array<char, 4096> a{};
        a.fill(' ');
        return a;
    }
};

TEST_F(CliHook, AnOversizedEventIsRefusedWithoutReadingItAll) {
    EndlessInput endless;
    std::istream in(&endless);
    std::ostringstream out;
    std::ostringstream err;
    const cli::CliEnv env{scratch_.path(), cache_env(), in, out, err, clock_};
    const std::vector<std::string_view> args{"hook", "pre-tool-use"};
    EXPECT_EQ(cli::run(args, env), Exit::ok);
    EXPECT_EQ(out.str(), "");
    EXPECT_NE(err.str().find("not a hook event"), std::string::npos);
    // Bounded: the cap plus one buffer, never "until EOF" (there is none).
    EXPECT_LE(endless.served(), (std::size_t{1} << 20) + 1 + 4096);
}

TEST_F(CliHook, NothingToSayPrintsNothing) {
    for (const auto& input : {
             event("Grep", "TODO|FIXME", repo()),    // no such symbols
             event("Grep", R"(\s+\d{3})", repo()),   // no words at all
             event("Read", "parseConfig", repo()),   // not a search tool
             event("Grep", "parseConfig", xdg()),    // no index at or above cwd
             std::string(R"({"tool_name":"Grep"})"), // no pattern
         }) {
        const auto r = hook(input);
        EXPECT_EQ(r.exit, Exit::ok) << input;
        EXPECT_EQ(r.out, "") << input;
    }
}

TEST_F(CliHook, BrokenInputFailsOpenWithAReasonOnStderr) {
    for (const std::string input : {"", "not json", "[1,2]", R"({"tool_input":7})",
                                    R"({"tool_name":"Grep","tool_input":{"pattern":3}})"}) {
        const auto r = hook(input);
        EXPECT_EQ(r.exit, Exit::ok) << input;
        EXPECT_EQ(r.out, "") << input;
    }
    EXPECT_NE(hook("not json").err.find("ulsp hook:"), std::string::npos);
}

TEST_F(CliHook, MisuseNeverExitsTwo) {
    const auto stdin_text = event("Grep", "parseConfig", repo());
    for (const auto& args :
         std::vector<std::vector<std::string_view>>{{"hook"},
                                                    {"hook", "post-tool-use"},
                                                    {"hook", "pre-tool-use", "--nope"},
                                                    {"hook", "pre-tool-use", "extra"}}) {
        const auto r = run(args, stdin_text, scratch_.path());
        EXPECT_EQ(r.exit, Exit::ok) << args.size();
        EXPECT_EQ(r.out, "");
        EXPECT_NE(r.err.find("ulsp hook:"), std::string::npos);
    }
}

} // namespace
} // namespace ulsp::test
