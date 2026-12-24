// The parts `ulsp report` is made of. End to end, with a canary:
// tests/engine/crash/binary_test.cpp.
#include "../core/temp_dir.hpp"
#include "engine/core/shell_word.hpp"
#include "report/report.hpp"

#include <gtest/gtest.h>

#include <map>
#include <optional>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

#include <fstream>
#include <string>

namespace {

namespace report = ulsp::report;
using ulsp::test::TempDir;

TEST(Report, TheRedactorTakesOutTheHomeDirectoryAndTheUserAsAWord) {
    const report::Redactor redact({"/u/ann"}, {"ann"});
    EXPECT_EQ(redact("[/u/ann/x/annex.ts] ann's /mnt/ann/y"),
              "[~/x/annex.ts] <user>'s /mnt/<user>/y");
    EXPECT_EQ(report::Redactor({"/"}, {""})("/a/b"), "/a/b");
}

TEST(Report, AWindowsHomeIsTakenOutHoweverItIsSpelled) {
    const report::Redactor redact({"C:\\Users\\alice"}, {"alice"});
    EXPECT_EQ(redact("c:\\users\\ALICE\\x.ts C:/Users/alice/y.ts C:\\USERS\\ALICE"),
              "~\\x.ts ~/y.ts ~");
    EXPECT_EQ(redact("ALICE's alicex"), "<user>'s alicex");
    // A POSIX home is case-sensitive: /u/Alice is somebody else's.
    EXPECT_EQ(report::Redactor({"/u/alice"}, {"alice"})("/u/Alice/x"), "/u/Alice/x");
}

// Windows compares names with Unicode case folding, not just ASCII's.
TEST(Report, AWindowsHomeMatchesBeyondAscii) {
    const report::Redactor elodie({"C:\\Users\\\u00C9lodie"}, {"\u00C9lodie"});
    EXPECT_EQ(elodie("c:\\users\\\u00E9lodie\\x \u00C9LODIE's \u00E9lodie"),
              "~\\x <user>'s <user>");
    const report::Redactor lukasz({"C:\\Users\\\u0141ukasz"}, {"\u0141ukasz"});
    EXPECT_EQ(lukasz("C:\\USERS\\\u0142UKASZ\\y"), "~\\y");
    const report::Redactor zoe({"C:\\Users\\Zo\u00EB"}, {"Zo\u00EB"});
    EXPECT_EQ(zoe("ZO\u00CB and zo\u00EB"), "<user> and <user>");
    // A different letter stays: e is not \u00E9.
    EXPECT_EQ(elodie("c:\\users\\elodie"), "c:\\users\\elodie");
}

TEST(Report, CaseFoldingCoversLatin1AndLatinExtendedA) {
    using report::simple_fold;
    EXPECT_EQ(simple_fold(U'A'), U'a');
    EXPECT_EQ(simple_fold(U'\u00C9'), U'\u00E9');
    EXPECT_EQ(simple_fold(U'\u00D7'), U'\u00D7') << "the multiplication sign has no case";
    EXPECT_EQ(simple_fold(U'\u00DE'), U'\u00FE');
    EXPECT_EQ(simple_fold(U'\u0100'), U'\u0101');
    EXPECT_EQ(simple_fold(U'\u0139'), U'\u013A');
    EXPECT_EQ(simple_fold(U'\u0141'), U'\u0142');
    EXPECT_EQ(simple_fold(U'\u0178'), U'\u00FF');
    EXPECT_EQ(simple_fold(U'\u017D'), U'\u017E');
    EXPECT_EQ(simple_fold(U'\u017F'), U's');
    EXPECT_EQ(simple_fold(U'\u0101'), U'\u0101');
    EXPECT_EQ(simple_fold(U'\u0131'), U'\u0131');
}

// macOS: $HOME under /var is /private/var once resolved, and the workspace root
// a report prints is resolved. Either spelling is the home directory.
TEST(Report, AHomeIsTakenOutAsWrittenAndAsResolved) {
    const report::Redactor redact({"/var/h/alice", "/private/var/h/alice"}, {"alice"});
    EXPECT_EQ(redact("/private/var/h/alice/work /var/h/alice/x"), "~/work ~/x");
    EXPECT_EQ(report::Redactor({"/u/alice", "/u/alice"}, {"alice"})("/u/alice/a"), "~/a");
}

// Windows: HOME may be a tools directory and USERPROFILE a profile named before
// the account was renamed. Every home the environment names goes.
// USER a shell alias, USERNAME the account: both are names of this user.
TEST(Report, EveryAccountNameTheEnvironmentHoldsIsTakenOut) {
    const std::map<std::string, std::string, std::less<>> env{
        {"USER", "al"}, {"USERNAME", "alice"}, {"LOGNAME", ""}, {"HOME", "/u/alice"}};
    const auto redact = report::redactor_for([&](std::string_view name) {
        const auto it = env.find(name);
        return it == env.end() || it->second.empty() ? std::nullopt
                                                     : std::optional<std::string>(it->second);
    });
    EXPECT_EQ(redact("alice ran al's job in /u/alice/w; also"),
              "<user> ran <user>'s job in ~/w; also");
}

TEST(Report, EveryHomeTheEnvironmentNamesIsTakenOut) {
    const report::Redactor redact({"/tools/home", "C:\\Users\\OldName"}, {"newname"});
    EXPECT_EQ(redact("c:\\users\\oldname\\a /tools/home/b"), "~\\a ~/b");
}

TEST(Report, AWindowsHomeMatchesInCyrillicAndGreekToo) {
    const report::Redactor ivan({"C:\\Users\\\u0418\u0432\u0430\u043D"},
                                {"\u0418\u0432\u0430\u043D"});
    EXPECT_EQ(ivan("C:\\Users\\\u0418\u0412\u0410\u041D\\x \u0438\u0432\u0430\u043D"),
              "~\\x <user>");
    const report::Redactor yolo({"C:\\Users\\\u0401\u043B\u043A\u0430"}, {"x"});
    EXPECT_EQ(yolo("c:\\users\\\u0451\u041B\u041A\u0410"), "~");
    const report::Redactor sofia({"C:\\Users\\\u03A3\u03BF\u03C6\u03AF\u03B1"}, {"x"});
    EXPECT_EQ(sofia("C:\\USERS\\\u03C3\u039F\u03A6\u038A\u0391"), "~");
}

TEST(Report, ACodeBlockIsFencedLongerThanAnyBacktickRunInIt) {
    EXPECT_EQ(report::fenced("a\n"), "```text\na\n```\n");
    EXPECT_EQ(report::fenced("a\n```\n# Heading\n"), "````text\na\n```\n# Heading\n````\n");
    EXPECT_EQ(report::fenced("x `````` y"), "```````text\nx `````` y\n```````\n")
        << "and a last line without a newline ends before the fence";
}

TEST(Report, ALogThatIsAFifoIsNotWaitedOn) {
#if !defined(_WIN32)
    const TempDir dir;
    // No writer will ever open it: a blocking open would hang the report here.
    ASSERT_EQ(::mkfifo((dir.path() / "daemon.log").c_str(), 0600), 0);
    EXPECT_EQ(report::log_section(dir.path() / "daemon.log", nullptr), "");
#endif
}

TEST(Report, AWorkspaceHashDependsOnTheReportsSalt) {
    EXPECT_EQ(report::hashed("/a", 1), report::hashed("/a", 1));
    EXPECT_NE(report::hashed("/a", 1), report::hashed("/a", 2));
    EXPECT_NE(report::hashed("/a", 1), report::hashed("/b", 1));
    EXPECT_EQ(report::hashed("/a", 1).size(), 12U);
}

TEST(Report, OfTheDaemonsStatusOnlyCountersAndKnownWordsAreKept) {
    const std::string text =
        "status: ok\nsummary: ulsp 0.4.1 (daemon, pid 7), up 5s\n"
        "version: 0.4.1\nuptime: 3m 20s\nanon_rss: 1.5 GiB\n- root: /u/ann/canary\n"
        "  symbols: 46,217\n  last_used: 1h 2m ago\n"
        "  state: warm\n  problem: cannot read canary\n"
        "  skipped_files:\n    canary/5: 7\n    state: canary\n"
        "  cache_dir: /u/ann/.cache/ulsp/1\n  epoch: 4\n"
        "log_records_lost: 2\n";
    const auto out = report::daemon_section(text, 1);
    EXPECT_EQ(out, "- version: 0.4.1\n- uptime: 3m 20s\n- anon_rss: 1.5 GiB\n- workspace: " +
                       report::hashed("/u/ann/canary", 1) +
                       "\n  - symbols: 46,217\n  - last_used: 1h 2m ago\n  - state: warm\n  - "
                       "epoch: 4\n- log_records_lost: 2\n");
    // Of a key it keeps, a value that is more than a number, its unit and the like stays out.
    for (const std::string value : {"canary", "5 canary", "5canary", "canary 5", "1.5 GiB canary",
                                    "5/canary", "", " 5", "s", "ago"}) {
        EXPECT_EQ(report::daemon_section("status: ok\nuptime: " + value + "\nepoch: 4\n", 1),
                  "- epoch: 4\n")
            << value;
    }
    EXPECT_EQ(report::daemon_section("daemon: not running (/run/user/1/x.sock)\n", 1),
              "Not running.\n");
    EXPECT_EQ(report::daemon_section("daemon: no handshake reply\n", 1), "Does not answer.\n");
}

TEST(Report, ALogLineIsItsTimeLevelAndPlace) {
    const TempDir dir;
    const auto file = dir.path() / "x.log";
    const std::string line = R"({"ts":"2026-12-16T10:00:00.000Z","level":"warn",)";
    std::ofstream(file) << "half a line\"}\n"
                        << line << R"("at":"engine/src/core/log.cpp:7","msg":"canary one"})" << "\n"
                        << line << R"("at":"engine/src/core/log.cpp:7","msg":"canary two"})" << "\n"
                        << line << R"("at":"/u/ann/canary.cpp:7","msg":"x"})" << "\n"
                        << line << R"("msg":"from an older version"})" << "\n"
                        << R"({"ts":"canary","level":"warn","msg":"x"})" << "\n"
                        << R"({"ts":"2026","level":"canary","msg":"x"})" << "\n";
    EXPECT_EQ(report::log_section(file, nullptr),
              "2026-12-16T10:00:00.000Z warn engine/src/core/log.cpp:7 (2 times)\n"
              "2026-12-16T10:00:00.000Z warn (place unknown) (2 times)\n");
    const report::Redactor names({"/u/ann"}, {"ann"});
    EXPECT_NE(report::log_section(file, &names).find("log.cpp:7 canary two"), std::string::npos);
    EXPECT_EQ(report::log_section(dir.path() / "none.log", nullptr), "");
}

TEST(Report, SettingsAreNamesNeverValues) {
    const TempDir dir;
    EXPECT_EQ(report::settings_section(dir.path()).find("ulsp.toml"), std::string::npos);
    std::ofstream(dir.path() / "ulsp.toml")
        << "[index]\nexclude = [\"canary/\"]\n[watch]\nquiet = \"77ms\"\n[languages]\n"
           "\"*.canary\" = \"c\"\n[layers.canary]\npaths = [\"a/\"]\n[canary]\ncanary = 1\n";
    const auto out = report::settings_section(dir.path());
    EXPECT_TRUE(out.starts_with("- ulsp.toml: index.exclude watch.quiet, 1 language overrides, "
                                "1 layers, 1 unknown keys\n"))
        << out;
    std::ofstream(dir.path() / "ulsp.toml") << "canary [";
    EXPECT_TRUE(report::settings_section(dir.path()).starts_with("- ulsp.toml: unusable (config"));
}

TEST(Report, TheIssueAddressFillsTheFormsFieldsAndStaysShort) {
    ulsp::crash::CrashFile crash = ulsp::crash::parse_crash_file(
        "crash-1-2.txt", "version: 0.4.1\ncommit: abc1234\nbuild: 12ab34cd\nplatform: linux-x64\n"
                         "signal: SIGSEGV (11)\nrequest: explore\nframes:\n  0x1f\n");
    const auto url = report::issue_url(&crash);
    EXPECT_TRUE(
        url.starts_with("https://github.com/developerz-ai/universal-lsp/issues/new?"
                        "template=bug.yml&version=0.4.1%20%28commit%20abc1234%2C%20build%2012ab34cd"
                        "%29&env=linux-x64%2C%20"))
        << url;
    EXPECT_NE(url.find("&title=Crash%3A%20SIGSEGV%20%2811%29%20in%20explore"), std::string::npos);
    EXPECT_NE(url.find("frames%3A%0A%20%200x1f%0A"), std::string::npos) << url;
    for (int i = 0; i < 64; ++i) {
        crash.frames.push_back("0x" + std::string(16, 'f'));
    }
    crash.fields.emplace_back("exception", std::string(2000, 'x'));
    EXPECT_LE(report::issue_url(&crash).size(), report::max_issue_url);
    // Every field is bounded, not only the crash: a long version cannot push the
    // address past what GitHub accepts once the frames are gone.
    for (const char* key : {"version", "commit", "build", "platform", "signal", "request"}) {
        crash.fields.emplace(crash.fields.begin(), key, std::string(5000, '%'));
    }
    EXPECT_LE(report::issue_url(&crash).size(), report::max_issue_url);
    EXPECT_EQ(report::issue_url(nullptr).find("&crash="), std::string::npos);
}

// The crashed build is the crash file's: a field it lacks is unknown, never this
// binary's, which may be another build since an update.
// A file's name is the user's to choose; only what a handler wrote is reported.
TEST(Report, ACrashIsReportedWithoutItsFileName) {
    const auto crash = ulsp::crash::parse_crash_file(
        "crash-private-project.txt", "version: 0.4.1\nsignal: SIGSEGV (11)\nframes:\n  0x10\n");
    const auto section = report::crash_section({crash});
    EXPECT_EQ(section.find("private-project"), std::string::npos) << section;
    EXPECT_NE(section.find("signal: SIGSEGV (11)"), std::string::npos) << section;
}

TEST(Report, ACrashsMissingIdentityIsUnknownNotThisBuilds) {
    const auto crash = ulsp::crash::parse_crash_file(
        "crash-1-2.txt", "version: 0.4.1\nsignal: SIGSEGV (11)\nframes:\n");
    const auto url = report::issue_url(&crash);
    EXPECT_NE(url.find("&version=0.4.1%20%28commit%20unknown%2C%20build%20unknown%29&env="
                       "unknown%2C%20"),
              std::string::npos)
        << url;
}

TEST(Report, TheGhCommandPostsTheFileAsTheIssueBody) {
    const ulsp::crash::CrashFile crash = ulsp::crash::parse_crash_file(
        "crash-1-2.txt", "version: 0.4.1\nsignal: SIGSEGV (11)\nrequest: explore\nframes:\n");
    using report::Shell;
    EXPECT_EQ(report::gh_command("/r/it's here.md", &crash, Shell::posix),
              "gh issue create --repo developerz-ai/universal-lsp --title 'Crash: SIGSEGV (11) in "
              "explore' --body-file '/r/it'\\''s here.md'");
    // PowerShell has no backslash escape inside single quotes: it doubles the quote.
    EXPECT_EQ(report::gh_command("C:\\r\\it's here.md", &crash, Shell::powershell),
              "gh issue create --repo developerz-ai/universal-lsp --title 'Crash: SIGSEGV (11) in "
              "explore' --body-file 'C:\\r\\it''s here.md'");
    EXPECT_TRUE(report::gh_command("/r/a.md", nullptr, Shell::posix)
                    .starts_with("gh issue create --repo developerz-ai/universal-lsp --title 'Bug "
                                 "in ulsp "));
#if defined(_WIN32)
    EXPECT_EQ(report::this_shell, Shell::powershell);
#else
    EXPECT_EQ(report::this_shell, Shell::posix);
#endif
}

// PowerShell ends a single-quoted string at any of five quote characters, the
// typographic ones too; doubling one is how it stays inside.
TEST(Report, EveryQuotePowerShellEndsAStringAtIsDoubled) {
    using ulsp::core::powershell_word;
    for (const std::string_view quote : {"'", "\u2018", "\u2019", "\u201A", "\u201B"}) {
        const std::string word = "a" + std::string(quote) + "b";
        EXPECT_EQ(powershell_word(word), "'a" + std::string(quote) + std::string(quote) + "b'")
            << word;
    }
    EXPECT_EQ(powershell_word("C:\\it\u2019s ok.md"), "'C:\\it\u2019\u2019s ok.md'");
    EXPECT_EQ(powershell_word("\u2017\u201C"), "'\u2017\u201C'") << "not a single quote";
}

TEST(Report, TheFileOpensWithAPlaceToSayWhatHappened) {
    EXPECT_TRUE(report::what_happened().starts_with("\n## What happened\n\n<!--"));
}

} // namespace
